#include "pipe_test_client.hpp"
#include "tc4/pluginsdk/pluginsdk.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace tc4::pluginsdk;
using namespace tc4::pluginsdk::testutil;
using namespace std::chrono_literals;

// 50 MiB name -> base64-in-base64 envelope exceeds the 64 MiB wire frame cap.
const std::string &hugeName() {
    static const std::string name(std::size_t{50} << 20U, 'n');
    return name;
}

class OversizedListFS final : public FileSystemPlugin {
  public:
    void list(const std::string &path,
              const EntryBatchSink &sink,
              HostServices & /*services*/) override {
        if (path == "/oversized-batch") {
            static_cast<void>(sink({Entry{.name = hugeName()}}));
            return;
        }
        if (path == "/oversized-second-batch") {
            if (!sink({Entry{.name = "first.txt", .size = 1}})) {
                return;
            }
            static_cast<void>(sink({Entry{.name = hugeName()}}));
            return;
        }
        static_cast<void>(sink({Entry{.name = "ok.txt", .size = 1}}));
    }

    Entry stat(const std::string &path, HostServices & /*services*/) override {
        return Entry{.name = path};
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t /*offset*/, HostServices & /*services*/) override {
        throw PluginError(ErrorKind::NotFound, path);
    }
};

class OversizedPacker final : public PackerPlugin {
  public:
    std::vector<std::string> extensions() const override { return {"big"}; }

    void listEntries(const std::string &archivePath,
                     const ArchiveEntrySink &sink,
                     HostServices & /*services*/) override {
        if (archivePath == "/trailing.big") {
            static_cast<void>(sink(ArchiveEntry{.path = hugeName()}));
            return;
        }
        if (archivePath == "/second-batch.big") {
            for (int i = 0; i < 256; ++i) {
                if (!sink(ArchiveEntry{.path = "ok-" + std::to_string(i)})) {
                    return;
                }
            }
            for (int i = 0; i < 256; ++i) {
                if (!sink(ArchiveEntry{.path = i == 0 ? hugeName() : "b-" + std::to_string(i)})) {
                    return;
                }
            }
            return;
        }
        // 256 entries fill one streamed intermediate batch; one huge path pushes it past 64 MiB.
        for (int i = 0; i < 256; ++i) {
            if (!sink(ArchiveEntry{.path = i == 0 ? hugeName() : "e" + std::to_string(i)})) {
                return;
            }
        }
    }

    void extract(const std::string & /*archivePath*/,
                 const std::string & /*entryPath*/,
                 const std::string & /*destinationPath*/,
                 HostServices & /*services*/) override {}
};

class LateActivityViewer final : public ViewerPlugin {
  public:
    Signal entered;
    Signal activity;
    Signal release;
    bool useReport = true;

    ViewerPriority priority(const std::string & /*filePath*/,
                            const QByteArray & /*prefix*/,
                            HostServices & /*services*/) override {
        return ViewerPriority::Preferred;
    }

    ViewerContent render(const std::string & /*filePath*/, int /*options*/, HostServices &services) override {
        entered.notify();
        if (activity.wait(5s)) {
            if (useReport) {
                static_cast<void>(services.report(Progress{.source = "late", .percent = 10}));
            } else {
                static_cast<void>(services.keepAlive());
            }
        }
        static_cast<void>(release.wait(services.stopToken(), 5s));
        services.throwIfCancelled();
        return ViewerContent::text("done");
    }
};

} // namespace

TEST_CASE("PluginServer finalizes oversized streamed batches with ErrorKind::Failed and stays healthy",
          "[pluginsdk][server][regression][oversize]") {
    SECTION("fs.list oversized first batch") {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.oversize1",
            .displayName = "Oversize1",
            .fileSystem = std::make_shared<OversizedListFS>(),
        });
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::list, Path{.path = "/oversized-batch"});
        const auto frames = client.readAllFor(2, 10s);
        REQUIRE(frames.size() == 1U);
        CHECK(frames.back().isFinal);
        REQUIRE(frames.back().error.has_value());
        CHECK(frames.back().error->kind == ErrorKind::Failed);

        client.sendRequest(3, method::list, Path{.path = "/ok"});
        const auto followUp = client.readAllFor(3);
        REQUIRE_FALSE(followUp.empty());
        CHECK(followUp.back().isFinal);
        CHECK_FALSE(followUp.back().error.has_value());
        CHECK(client.finish() == 0);
    }

    SECTION("fs.list oversized batch after valid intermediate batch") {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.oversize2",
            .displayName = "Oversize2",
            .fileSystem = std::make_shared<OversizedListFS>(),
        });
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::list, Path{.path = "/oversized-second-batch"});
        const auto frames = client.readAllFor(2, 10s);
        REQUIRE(frames.size() == 2U);
        CHECK_FALSE(frames[0].isFinal);
        CHECK_FALSE(frames[0].error.has_value());
        CHECK(frames[1].isFinal);
        REQUIRE(frames[1].error.has_value());
        CHECK(frames[1].error->kind == ErrorKind::Failed);

        client.sendRequest(3, method::stat, Path{.path = "/ok"});
        const auto followUp = client.readResponse();
        REQUIRE(followUp.has_value());
        CHECK_FALSE(followUp->error.has_value());
        CHECK(client.finish() == 0);
    }

    SECTION("archive.entries oversized intermediate batch") {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.oversize3",
            .displayName = "Oversize3",
            .packer = std::make_shared<OversizedPacker>(),
        });
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::archiveEntries, Path{.path = "/x.big"});
        const auto frames = client.readAllFor(2, 10s);
        REQUIRE(frames.size() == 1U);
        CHECK(frames.back().isFinal);
        REQUIRE(frames.back().error.has_value());
        CHECK(frames.back().error->kind == ErrorKind::Failed);
        CHECK(client.finish() == 0);
    }

    SECTION("archive.entries oversized batch after valid intermediate batch and trailing batch") {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.oversize4",
            .displayName = "Oversize4",
            .packer = std::make_shared<OversizedPacker>(),
        });
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::archiveEntries, Path{.path = "/second-batch.big"});
        const auto frames = client.readAllFor(2, 10s);
        REQUIRE(frames.size() == 2U);
        CHECK_FALSE(frames[0].isFinal);
        CHECK(frames[1].isFinal);
        REQUIRE(frames[1].error.has_value());
        CHECK(frames[1].error->kind == ErrorKind::Failed);

        client.sendRequest(3, method::archiveEntries, Path{.path = "/trailing.big"});
        const auto trailing = client.readAllFor(3, 10s);
        REQUIRE(trailing.size() == 1U);
        CHECK(trailing.back().isFinal);
        REQUIRE(trailing.back().error.has_value());
        CHECK(trailing.back().error->kind == ErrorKind::Failed);
        CHECK(client.finish() == 0);
    }
}

TEST_CASE("PluginServer plugin activity after maxAutoKeepAlive expiry re-arms automatic keep-alives",
          "[pluginsdk][server][regression][keepalive]") {
    const bool useReport = GENERATE(true, false);
    CAPTURE(useReport);
    auto viewer = std::make_shared<LateActivityViewer>();
    viewer->useReport = useReport;
    PipeTestClient client;
    client.startInProcess(
        PluginServerConfig{
            .id = "com.example.rearm", .displayName = "Rearm", .viewer = viewer},
        PluginServerOptions{.keepAliveInterval = 30ms, .maxAutoKeepAlive = 100ms});
    static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive));

    client.sendRequest(2, method::viewerRender, ViewFile{.path = "/blocked"});
    REQUIRE(viewer->entered.wait());

    // Initial budget expires: a few heartbeats, then silence.
    std::size_t initial = 0;
    while (client.readResponse(200ms)) {
        ++initial;
    }
    CHECK(initial >= 2U);

    // Plugin proves it is alive; budget resets and automatic heartbeats must resume.
    viewer->activity.notify();
    std::size_t emptyAfter = 0;
    std::size_t framesAfter = 0;
    while (const auto frame = client.readResponse(200ms)) {
        ++framesAfter;
        if (!frame->payload) {
            ++emptyAfter;
        }
    }
    CHECK(framesAfter >= 1U);
    // keepAlive() itself emits one empty frame, so require at least one auto heartbeat beyond it.
    CHECK(emptyAfter >= (useReport ? 1U : 2U));

    viewer->release.notify();
    const auto finalFrame = client.readResponse();
    REQUIRE(finalFrame.has_value());
    CHECK(finalFrame->isFinal);
    CHECK_FALSE(finalFrame->error.has_value());
    CHECK(client.finish() == 0);
}
