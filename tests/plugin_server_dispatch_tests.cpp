#include "pipe_test_client.hpp"
#include "tc4/pluginsdk/pluginsdk.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
using namespace tc4::pluginsdk;
using namespace tc4::pluginsdk::testutil;

class StubWritablePacker final : public WritablePackerPlugin {
  public:
    int entryCount = 300; // > 256 to prove multi-batch archive.entries streaming

    std::vector<std::string> extensions() const override { return {"stub", "stb"}; }

    void listEntries(const std::string & /*archivePath*/,
                     const ArchiveEntrySink &sink,
                     HostServices &services) override {
        for (int i = 0; i < entryCount; ++i) {
            services.throwIfCancelled();
            if (!sink(ArchiveEntry{.path = "item-" + std::to_string(i),
                                   .isDirectory = (i == 0),
                                   .size = 1024 + i,
                                   .packedSize = 512 + i,
                                   .modifiedUnixSeconds = 1'735'689'600.0,
                                   .isEncrypted = (i == 1),
                                   .method = "Deflate"})) {
                return;
            }
        }
    }

    void extract(const std::string & /*archivePath*/,
                 const std::string &entryPath,
                 const std::string &destinationPath,
                 HostServices &services) override {
        static_cast<void>(services.report(Progress{.source = entryPath,
                                                   .destination = destinationPath,
                                                   .bytesTransferred = 512,
                                                   .totalBytes = 1024,
                                                   .percent = 50}));
    }

    void pack(const std::string &archivePath,
              const std::vector<PackInput> &files,
              const PackerOptions &options,
              HostServices &services) override {
        lastOptions = options;
        const std::string source = files.empty() ? "none" : files.front().pathInArchive;
        static_cast<void>(services.report(
            Progress{.source = source, .destination = archivePath, .percent = 100}));
    }

    PackerOptions lastOptions;
};

class StubReadOnlyPacker final : public PackerPlugin {
  public:
    std::vector<std::string> extensions() const override { return {"roarc"}; }
    void listEntries(const std::string & /*archivePath*/,
                     const ArchiveEntrySink &sink,
                     HostServices & /*services*/) override {
        static_cast<void>(sink(ArchiveEntry{.path = "only.txt", .size = 4}));
    }
    void extract(const std::string & /*archivePath*/,
                 const std::string & /*entryPath*/,
                 const std::string & /*destinationPath*/,
                 HostServices & /*services*/) override {}
};

class AllCasesViewer final : public ViewerPlugin {
  public:
    std::mutex mutex;
    QByteArray lastPrefix;
    int lastOptions = -1;

    ViewerPriority priority(const std::string &filePath,
                            const QByteArray &prefix,
                            HostServices & /*services*/) override {
        {
            const std::scoped_lock lock(mutex);
            lastPrefix = prefix;
        }
        if (filePath.ends_with(".force")) {
            return ViewerPriority::Force;
        }
        if (filePath.ends_with(".pref")) {
            return ViewerPriority::Preferred;
        }
        if (filePath.ends_with(".fb")) {
            return ViewerPriority::Fallback;
        }
        return ViewerPriority::Decline;
    }

    ViewerContent render(const std::string &filePath, int options, HostServices & /*services*/) override {
        {
            const std::scoped_lock lock(mutex);
            lastOptions = options;
        }
        if (filePath == "/t") {
            return ViewerContent::text("plain");
        }
        if (filePath == "/h") {
            return ViewerContent::html("<p>hi</p>");
        }
        if (filePath == "/i") {
            return ViewerContent::image(QByteArray("\x89\x50", 2));
        }
        if (filePath == "/p") {
            return ViewerContent::pdf(QByteArray("%PDF"));
        }
        if (filePath == "/k") {
            return ViewerContent::properties({
                ViewProperty{.group = "Camera", .name = "Model", .value = "X100V"},
                ViewProperty{.name = "Size", .value = "100"},
            });
        }
        throw PluginError(ErrorKind::Failed, "unknown fixture");
    }
};

class ProgressViewer final : public ViewerPlugin {
  public:
    Signal entered;
    Signal release;
    bool gate = false;
    std::atomic<bool> reportAfterCancelReturnedFalse{false};
    std::atomic<bool> sawKeepAliveSupport{false};
    std::atomic<bool> sawCancelSupport{false};

    ViewerPriority
    priority(const std::string & /*filePath*/, const QByteArray & /*prefix*/, HostServices & /*services*/) override {
        return ViewerPriority::Preferred;
    }

    ViewerContent render(const std::string &filePath, int /*options*/, HostServices &services) override {
        sawKeepAliveSupport.store(services.supportsKeepAlive());
        sawCancelSupport.store(services.supportsCancellation());
        static_cast<void>(services.report(Progress{
            .source = filePath, .bytesTransferred = 1, .totalBytes = 2, .percent = 50}));
        entered.notify();
        if (gate) {
            static_cast<void>(release.wait(services.stopToken()));
            if (services.isCancelled()) {
                const bool ok = services.report(Progress{.source = filePath, .percent = 90});
                reportAfterCancelReturnedFalse.store(!ok);
                throw PluginError(ErrorKind::Cancelled, {});
            }
        }
        return ViewerContent::text("rendered:" + filePath);
    }
};

class AllCasesContent final : public ContentProvider {
  public:
    std::vector<FieldDescriptor> fields() const override {
        return {
            {.id = {.value = "f.text"}, .displayName = "Text", .kind = FieldKind::Text},
            {.id = {.value = "f.num"}, .displayName = "Num", .kind = FieldKind::Number},
            {.id = {.value = "f.dec"}, .displayName = "Dec", .kind = FieldKind::Decimal},
            {.id = {.value = "f.bool"}, .displayName = "Bool", .kind = FieldKind::Boolean},
            {.id = {.value = "f.date"}, .displayName = "Date", .kind = FieldKind::Date},
        };
    }

    std::optional<FieldValue>
    value(const FieldId &field, const std::string &filePath, HostServices & /*services*/) override {
        if (filePath == "/nil") {
            return std::nullopt;
        }
        if (filePath == "/err") {
            throw PluginError(ErrorKind::PermissionDenied, "locked");
        }
        if (field.value == "f.text") {
            return Text{.value = filePath};
        }
        if (field.value == "f.num") {
            return Number{.value = 42};
        }
        if (field.value == "f.dec") {
            return Decimal{.value = 12.5, .display = "12.5 MP"};
        }
        if (field.value == "f.bool") {
            return Boolean{.value = true};
        }
        if (field.value == "f.date") {
            return Date{.unixSeconds = 1'735'689'600.0};
        }
        return std::nullopt;
    }
};

} // namespace

TEST_CASE("PluginServer dispatches PackerPlugin multi-batch entries, extract keep-alives, and pack",
          "[pluginsdk][server][packer]") {
    for (const int mask : {hostsvc::singleReplyKeepAlive, 0}) {
        auto packer = std::make_shared<StubWritablePacker>();
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.packer",
            .displayName = "Packer",
            .packer = packer,
        });
        const Hello hello = client.sendHello(mask);
        CHECK(hello.packerCapabilities == std::optional<int>(pkcap::create));
        CHECK(hello.packerExtensions == std::optional<std::vector<std::string>>({"stub", "stb"}));

        // 300 entries -> 2 frames (256 non-final + 44 final).
        client.sendRequest(2, method::archiveEntries, Path{.path = "/a.stub"});
        const auto entryFrames = client.readAllFor(2);
        REQUIRE(entryFrames.size() == 2);
        CHECK_FALSE(entryFrames[0].isFinal);
        CHECK(entryFrames[1].isFinal);
        std::size_t total = 0;
        for (const auto &frame : entryFrames) {
            const auto batch = decodePayload<ArchiveEntries>(*frame.payload);
            REQUIRE(batch.has_value());
            total += batch->entries.size();
        }
        CHECK(total == 300U);

        // archive.extract keep-alive gating.
        client.sendRequest(
            3,
            method::archiveExtract,
            Extract{.archive = "/a.stub", .entry = "item-1", .destination = "/tmp/out"});
        const auto extractFrames = client.readAllFor(3);
        REQUIRE_FALSE(extractFrames.empty());
        CHECK_FALSE(extractFrames.back().error.has_value());
        if (mask == 0) {
            CHECK(extractFrames.size() == 1);
        } else {
            REQUIRE(extractFrames.size() == 2);
            CHECK_FALSE(extractFrames[0].isFinal);
            const auto prog = decodePayload<WireProgress>(*extractFrames[0].payload);
            REQUIRE(prog.has_value());
            CHECK(prog->source == std::optional<std::string>("item-1"));
            CHECK(prog->percent == std::optional<int>(50));
        }

        // archive.pack options forwarding + keep-alive gating.
        client.sendRequest(
            4,
            method::archivePack,
            Pack{.archive = "/out.stub",
                 .files = {PackInput{.source = "/src/a", .pathInArchive = "a"}},
                 .savePaths = false,
                 .compressionLevel = 6});
        const auto packFrames = client.readAllFor(4);
        CHECK(packFrames.size() == (mask == 0 ? 1U : 2U));
        CHECK(packer->lastOptions == PackerOptions{.savePaths = false, .compressionLevel = 6});

        CHECK(client.finish() == 0);
    }

    // Read-only PackerPlugin declares packerCapabilities == 0 and refuses archive.pack.
    PipeTestClient roClient;
    roClient.startInProcess(PluginServerConfig{
        .id = "com.example.roarc",
        .displayName = "ROArc",
        .packer = std::make_shared<StubReadOnlyPacker>(),
    });
    const Hello roHello = roClient.sendHello();
    CHECK(roHello.packerCapabilities == std::optional<int>(0));
    roClient.sendRequest(2, method::archivePack, Pack{.archive = "/out.roarc"});
    const auto packReply = roClient.readResponse();
    REQUIRE(packReply.has_value());
    REQUIRE(packReply->error.has_value());
    CHECK(packReply->error->kind == ErrorKind::NotSupported);
    CHECK(roClient.finish() == 0);
}

TEST_CASE("PluginServer dispatches ViewerPlugin and ContentProvider across all kinds",
          "[pluginsdk][server][viewer][content]") {
    auto viewer = std::make_shared<AllCasesViewer>();
    auto content = std::make_shared<AllCasesContent>();
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.vc",
        .displayName = "VC",
        .viewer = viewer,
        .content = content,
    });
    static_cast<void>(client.sendHello());

    // viewer.priority
    client.sendRequest(
        2, method::viewerPriority, ViewFile{.path = "/doc.force", .prefix = QByteArray("\xDE\xAD", 2)});
    const auto prioReply = client.readResponse();
    REQUIRE(prioReply.has_value());
    CHECK(decodePayload<ViewPriority>(*prioReply->payload)->priority == ViewerPriority::Force);
    {
        const std::scoped_lock lock(viewer->mutex);
        CHECK(viewer->lastPrefix == QByteArray("\xDE\xAD", 2));
    }

    // viewer.render all 5 ViewerContent variants + options.
    struct Case {
        const char *path;
        int opts;
        const char *kind;
    };
    const std::vector<Case> cases{
        {"/t", viewopt::wrapText, "text"},
        {"/h", viewopt::quickView, "html"},
        {"/i", 0, "image"},
        {"/p", 0, "pdf"},
        {"/k", viewopt::wrapText | viewopt::quickView, "properties"},
    };
    int reqId = 10;
    for (const auto &item : cases) {
        client.sendRequest(
            reqId++, method::viewerRender, ViewFile{.path = item.path, .options = item.opts});
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK_FALSE(reply->error.has_value());
        const auto rendered = decodePayload<ViewContent>(*reply->payload);
        REQUIRE(rendered.has_value());
        CHECK(rendered->kind == item.kind);
        {
            const std::scoped_lock lock(viewer->mutex);
            CHECK(viewer->lastOptions == item.opts);
        }
    }

    // content.fields
    client.sendRequest(20, method::contentFields, QByteArray("{}"));
    const auto fields = decodePayload<Fields>(*client.readResponse()->payload);
    REQUIRE(fields.has_value());
    REQUIRE(fields->fields.size() == 5U);

    // content.value all 5 FieldValue kinds + nullopt (empty) + error.
    for (const char *fid : {"f.text", "f.num", "f.dec", "f.bool", "f.date"}) {
        client.sendRequest(reqId++, method::contentValue, FieldRequest{.field = fid, .path = "/x"});
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK_FALSE(reply->error.has_value());
        CHECK(decodePayload<FieldValueDTO>(*reply->payload).has_value());
    }

    client.sendRequest(40, method::contentValue, FieldRequest{.field = "f.text", .path = "/nil"});
    const auto nilReply = client.readResponse();
    REQUIRE(nilReply.has_value());
    CHECK_FALSE(nilReply->error.has_value());
    CHECK_FALSE(nilReply->payload.has_value());

    client.sendRequest(41, method::contentValue, FieldRequest{.field = "f.text", .path = "/err"});
    const auto errReply = client.readResponse();
    REQUIRE(errReply.has_value());
    REQUIRE(errReply->error.has_value());
    CHECK(errReply->error->kind == ErrorKind::PermissionDenied);
    CHECK(errReply->error->detail == "locked");

    CHECK(client.finish() == 0);
}

TEST_CASE("PluginServer viewer.render keep-alive gating matrix, cancel, and concurrent request isolation",
          "[pluginsdk][server][viewer][keepalive]") {
    // Gating matrix across bitmasks including unknown high bits.
    for (const int mask : {0, 1, 2, 3, 257, 258, 259}) {
        auto viewer = std::make_shared<ProgressViewer>();
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.vm",
            .displayName = "VM",
            .viewer = viewer,
        });
        static_cast<void>(client.sendHello(mask));
        client.sendRequest(2, method::viewerRender, ViewFile{.path = "/doc.bin"});
        const auto frames = client.readAllFor(2);
        const bool expectKeepAlive = (mask & hostsvc::singleReplyKeepAlive) != 0;
        CHECK(viewer->sawKeepAliveSupport.load() == expectKeepAlive);
        CHECK(viewer->sawCancelSupport.load() == ((mask & hostsvc::requestCancellation) != 0));
        REQUIRE(frames.size() == (expectKeepAlive ? 2U : 1U));
        if (expectKeepAlive) {
            CHECK_FALSE(frames[0].isFinal);
            CHECK(decodePayload<WireProgress>(*frames[0].payload)->source ==
                  std::optional<std::string>("/doc.bin"));
        }
        CHECK(frames.back().isFinal);
        CHECK(client.finish() == 0);
    }

    // Cancel mid-render: report() after cancel returns false and emits zero keep-alives after cancel.
    {
        auto viewer = std::make_shared<ProgressViewer>();
        viewer->gate = true;
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.vc",
            .displayName = "VC",
            .viewer = viewer,
        });
        static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive |
                                           hostsvc::requestCancellation));
        client.sendRequest(2, method::viewerRender, ViewFile{.path = "/slow.doc"});
        REQUIRE(viewer->entered.wait());

        const auto keepAlive = client.readResponse();
        REQUIRE(keepAlive.has_value());
        CHECK(keepAlive->id == 2);
        CHECK_FALSE(keepAlive->isFinal);

        client.sendRequest(99, method::cancel, Cancel{.id = 2});
        const auto terminal = client.readResponse();
        REQUIRE(terminal.has_value());
        CHECK(terminal->id == 2);
        CHECK(terminal->isFinal);
        REQUIRE(terminal->error.has_value());
        CHECK(terminal->error->kind == ErrorKind::Cancelled);
        CHECK(viewer->reportAfterCancelReturnedFalse.load());
        CHECK(client.finish() == 0);
    }

    // Concurrent overlapping viewer.render + archive.extract isolate request IDs accurately.
    {
        auto viewer = std::make_shared<ProgressViewer>();
        viewer->gate = true;
        auto packer = std::make_shared<StubWritablePacker>();
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{
            .id = "com.example.vconc",
            .displayName = "VConc",
            .packer = packer,
            .viewer = viewer,
        });
        static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive |
                                           hostsvc::requestCancellation));

        client.sendRequest(2, method::viewerRender, ViewFile{.path = "/first.doc"});
        REQUIRE(viewer->entered.wait());
        client.sendRequest(
            3,
            method::archiveExtract,
            Extract{.archive = "/a.stub", .entry = "e.txt", .destination = "/tmp/out"});

        viewer->release.notify();
        const auto collected = client.collectUntilFinal({2, 3});
        REQUIRE(collected.contains(2));
        REQUIRE(collected.contains(3));
        REQUIRE(collected.at(2).size() == 2U);
        CHECK(decodePayload<WireProgress>(*collected.at(2)[0].payload)->source ==
              std::optional<std::string>("/first.doc"));
        REQUIRE(collected.at(3).size() == 2U);
        CHECK(decodePayload<WireProgress>(*collected.at(3)[0].payload)->source ==
              std::optional<std::string>("e.txt"));
        CHECK(client.finish() == 0);
    }
}
