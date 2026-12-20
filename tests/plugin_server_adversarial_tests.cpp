// Adversarial PluginServer coverage for the SDK 2 contract edges that the
// feature-level suites do not pin explicitly: chunk bounds, unknown/negative
// handles, streaming terminators, exception and oversize mapping, cancel
// silence, stderr isolation, HostHello field validation, keep-alive gating,
// writer poisoning, and frame-level termination.

#include "pipe_test_client.hpp"
#include "tc4/pluginsdk/pluginsdk.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#ifdef TC4_SAMPLE_MEMORYFS_BUNDLE_DIR
#include <filesystem>
#endif

namespace {
using namespace tc4::pluginsdk;
using namespace tc4::pluginsdk::testutil;
using namespace std::chrono_literals;

QByteArray rawJson(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::size_t countFramesFor(const std::vector<Response> &frames, bool wantFinal) {
    std::size_t n = 0;
    for (const auto &frame : frames) {
        if (frame.isFinal == wantFinal) {
            ++n;
        }
    }
    return n;
}

// Reader that serves exactly the requested size (bounded) or EOF on demand.
class SizedReadStream final : public PluginReadStream {
  public:
    explicit SizedReadStream(std::int64_t remaining) : remaining_(remaining) {}
    QByteArray read(int maxBytes, HostServices & /*services*/) override {
        if (remaining_ <= 0) {
            return {};
        }
        const auto take = static_cast<qsizetype>(std::min<std::int64_t>(remaining_, maxBytes));
        remaining_ -= take;
        return QByteArray(take, 'z');
    }

  private:
    std::int64_t remaining_;
};

class NullWrite final : public PluginWriteStream {
  public:
    explicit NullWrite(std::atomic<int> &aborts) : aborts_(aborts) {}
    void write(const QByteArray & /*data*/, HostServices & /*services*/) override {}
    void commit(HostServices & /*services*/) override {}
    void abort() override { aborts_.fetch_add(1); }

  private:
    std::atomic<int> &aborts_;
};

class AdversarialFS final : public FileSystemPlugin, public WritableFileSystem {
  public:
    std::atomic<int> aborts{0};
    std::atomic<int> statCalls{0};
    Signal blockedEntered;
    Signal blockedRelease;

    void list(const std::string &path, const EntryBatchSink &sink, HostServices &services) override {
        if (path == "/only-empty-batches") {
            static_cast<void>(sink({}));
            static_cast<void>(sink({}));
            static_cast<void>(sink({}));
            return;
        }
        if (path == "/blocked") {
            blockedEntered.notify();
            static_cast<void>(blockedRelease.wait(services.stopToken(), 2s));
            services.throwIfCancelled();
            static_cast<void>(sink({Entry{.name = "late.txt"}}));
            return;
        }
        static_cast<void>(sink({Entry{.name = "ok.txt", .size = 1}}));
    }

    Entry stat(const std::string &path, HostServices &services) override {
        statCalls.fetch_add(1);
        if (path == "/log") {
            services.log(LogEvent{.kind = LogEvent::Kind::ImportantError,
                                  .message = "adversarial-stderr-marker"});
        }
        if (path == "/throw-int") {
            throw 42; // NOLINT: deliberately non-std exception
        }
        if (path == "/blocked") {
            blockedEntered.notify();
            static_cast<void>(blockedRelease.wait(services.stopToken(), 2s));
        }
        return Entry{.name = path, .size = 1};
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t /*offset*/, HostServices & /*services*/) override {
        if (path == "/eight-mib") {
            return std::make_unique<SizedReadStream>(static_cast<std::int64_t>(kMaxChunkBytes));
        }
        return std::make_unique<SizedReadStream>(0);
    }

    std::unique_ptr<PluginWriteStream> openWrite(const std::string & /*path*/,
                                                 std::optional<std::uint64_t> /*resumeAt*/,
                                                 HostServices & /*services*/) override {
        return std::make_unique<NullWrite>(aborts);
    }
};

class EmptyPacker final : public PackerPlugin {
  public:
    int entryCount = 0;
    std::vector<std::string> extensions() const override { return {"adv"}; }
    void listEntries(const std::string & /*archivePath*/,
                     const ArchiveEntrySink &sink,
                     HostServices & /*services*/) override {
        for (int i = 0; i < entryCount; ++i) {
            if (!sink(ArchiveEntry{.path = "e" + std::to_string(i), .size = 1})) {
                return;
            }
        }
    }
    void extract(const std::string & /*archivePath*/,
                 const std::string & /*entryPath*/,
                 const std::string & /*destinationPath*/,
                 HostServices & /*services*/) override {}
};

class GatedViewer final : public ViewerPlugin {
  public:
    Signal entered;
    Signal release;
    Signal reportTrigger;
    bool reportOnce = false;

    ViewerPriority priority(const std::string & /*filePath*/,
                            const QByteArray & /*prefix*/,
                            HostServices & /*services*/) override {
        return ViewerPriority::Preferred;
    }

    ViewerContent render(const std::string & /*filePath*/, int /*options*/, HostServices &services) override {
        entered.notify();
        if (reportOnce && reportTrigger.wait(2s)) {
            static_cast<void>(services.report(Progress{.source = "activity", .percent = 10}));
        }
        static_cast<void>(release.wait(services.stopToken(), 5s));
        services.throwIfCancelled();
        return ViewerContent::text("done");
    }
};

PluginServerConfig fsConfig(const std::shared_ptr<AdversarialFS> &fs) {
    return PluginServerConfig{.id = "com.example.adversarial", .displayName = "Adv", .fileSystem = fs};
}

std::int64_t openHandle(PipeTestClient &client, int id, const char *methodName, const QByteArray &payload) {
    client.sendRequest(id, methodName, payload);
    const auto reply = client.readResponse();
    if (!reply || reply->error || !reply->payload) {
        throw std::runtime_error("open failed");
    }
    const auto handle = decodePayload<Handle>(*reply->payload);
    if (!handle) {
        throw std::runtime_error("open returned no handle");
    }
    return handle->handle;
}

} // namespace

TEST_CASE("adversarial (a): fs.readChunk enforces 1..kMaxChunkBytes and serves exactly 8 MiB",
          "[pluginsdk][server][adversarial][fs]") {
    auto fs = std::make_shared<AdversarialFS>();
    PipeTestClient client;
    client.startInProcess(fsConfig(fs));
    static_cast<void>(client.sendHello());

    const auto big = openHandle(client, 2, method::openRead, encodePayload(OpenRead{.path = "/eight-mib"}));
    const auto bigD = static_cast<double>(big);

    // Negative and above-cap maxBytes fail with Failed (decode bounds), never touching the stream.
    for (const double maxBytes : {-1.0, -8388608.0, static_cast<double>(kMaxChunkBytes) + 1.0}) {
        client.sendRequest(3, method::readChunk, rawJson({{"handle", bigD}, {"maxBytes", maxBytes}}));
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::Failed);
    }

    // Exactly kMaxChunkBytes is accepted and delivered intact.
    client.sendRequest(4, method::readChunk,
                       ReadChunk{.handle = big, .maxBytes = static_cast<int>(kMaxChunkBytes)});
    const auto full = client.readResponse(10s);
    REQUIRE(full.has_value());
    REQUIRE_FALSE(full->error.has_value());
    const auto fullChunk = decodePayload<Chunk>(*full->payload);
    REQUIRE(fullChunk.has_value());
    CHECK(std::cmp_equal(fullChunk->data.size(), kMaxChunkBytes));

    // Then EOF: empty read() -> Chunk{data: ""} (success, not an error).
    client.sendRequest(5, method::readChunk, ReadChunk{.handle = big, .maxBytes = 1});
    const auto eof = client.readResponse();
    REQUIRE(eof.has_value());
    REQUIRE_FALSE(eof->error.has_value());
    REQUIRE(eof->isFinal);
    const auto eofChunk = decodePayload<Chunk>(*eof->payload);
    REQUIRE(eofChunk.has_value());
    CHECK(eofChunk->data.isEmpty());

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (b): unknown, closed, and negative handles map NotFound; close/abort idempotent",
          "[pluginsdk][server][adversarial][fs]") {
    auto fs = std::make_shared<AdversarialFS>();
    PipeTestClient client;
    client.startInProcess(fsConfig(fs), PluginServerOptions{.maxOpenHandles = 1});
    static_cast<void>(client.sendHello());

    int id = 2;
    for (const std::int64_t unknown :
         {std::int64_t{987654}, std::int64_t{-7}, std::int64_t{-(std::int64_t{1} << 53)}}) {
        client.sendRequest(id++, method::readChunk, ReadChunk{.handle = unknown, .maxBytes = 4});
        auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::NotFound);

        client.sendRequest(id++, method::writeChunk, WriteChunk{.handle = unknown, .data = "x"});
        reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::NotFound);

        client.sendRequest(id++, method::commitWrite, Handle{.handle = unknown});
        reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::NotFound);

        for (const char *idempotent : {method::closeRead, method::abortWrite}) {
            client.sendRequest(id++, idempotent, Handle{.handle = unknown});
            reply = client.readResponse();
            REQUIRE(reply.has_value());
            CHECK(reply->isFinal);
            CHECK_FALSE(reply->error.has_value());
            CHECK_FALSE(reply->payload.has_value());
        }
    }

    // Non-whole and out-of-range handle numbers are refused as Failed, not NotFound.
    for (const double bad : {1.5, 1e30, -1e30}) {
        client.sendRequest(id++, method::readChunk, rawJson({{"handle", bad}, {"maxBytes", 4}}));
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::Failed);
    }

    // maxOpenHandles counts readers + writers together, and closing releases the slot.
    const auto w = openHandle(client, id++, method::openWrite, encodePayload(OpenWrite{.path = "/w"}));
    client.sendRequest(id++, method::openRead, OpenRead{.path = "/r"});
    const auto overflow = client.readResponse();
    REQUIRE(overflow.has_value());
    REQUIRE(overflow->error.has_value());
    CHECK(overflow->error->kind == ErrorKind::Failed);

    // A commitWrite after abort on the same handle is NotFound.
    client.sendRequest(id++, method::abortWrite, Handle{.handle = w});
    REQUIRE_FALSE(client.readResponse()->error.has_value());
    CHECK(fs->aborts.load() == 1);
    client.sendRequest(id++, method::commitWrite, Handle{.handle = w});
    const auto afterAbort = client.readResponse();
    REQUIRE(afterAbort.has_value());
    REQUIRE(afterAbort->error.has_value());
    CHECK(afterAbort->error->kind == ErrorKind::NotFound);

    const auto r = openHandle(client, id++, method::openRead, encodePayload(OpenRead{.path = "/r"}));
    client.sendRequest(id++, method::closeRead, Handle{.handle = r});
    CHECK_FALSE(client.readResponse()->error.has_value());

    CHECK(client.finish() == 0);
    CHECK(fs->aborts.load() == 1); // no leaked writer left for EOF cleanup
}

TEST_CASE("adversarial (c): streams always end with exactly one isFinal frame, even when empty",
          "[pluginsdk][server][adversarial][stream]") {
    auto fs = std::make_shared<AdversarialFS>();
    auto packer = std::make_shared<EmptyPacker>();
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.adv-stream", .displayName = "AdvStream", .fileSystem = fs, .packer = packer});
    static_cast<void>(client.sendHello());

    // fs.list emitting only empty batches -> zero chunk frames, one final empty Entries.
    client.sendRequest(2, method::list, Path{.path = "/only-empty-batches"});
    const auto listFrames = client.readAllFor(2);
    REQUIRE(listFrames.size() == 1);
    CHECK(listFrames[0].isFinal);
    REQUIRE(listFrames[0].payload.has_value());
    const auto listPayload = decodePayload<Entries>(*listFrames[0].payload);
    REQUIRE(listPayload.has_value());
    CHECK(listPayload->entries.empty());

    // archive.entries with zero entries -> exactly one final frame with an empty list.
    client.sendRequest(3, method::archiveEntries, Path{.path = "/empty.adv"});
    const auto emptyArchive = client.readAllFor(3);
    REQUIRE(emptyArchive.size() == 1);
    CHECK(emptyArchive[0].isFinal);
    CHECK_FALSE(emptyArchive[0].error.has_value());
    const auto emptyEntries = decodePayload<ArchiveEntries>(*emptyArchive[0].payload);
    REQUIRE(emptyEntries.has_value());
    CHECK(emptyEntries->entries.empty());

    // archive.entries with exactly one full batch (256) -> 1 chunk + 1 final, 256 entries total.
    packer->entryCount = 256;
    client.sendRequest(4, method::archiveEntries, Path{.path = "/full.adv"});
    const auto fullArchive = client.readAllFor(4);
    REQUIRE_FALSE(fullArchive.empty());
    CHECK(countFramesFor(fullArchive, /*wantFinal=*/true) == 1);
    CHECK(fullArchive.back().isFinal);
    std::size_t total = 0;
    for (const auto &frame : fullArchive) {
        REQUIRE(frame.payload.has_value());
        const auto batch = decodePayload<ArchiveEntries>(*frame.payload);
        REQUIRE(batch.has_value());
        total += batch->entries.size();
    }
    CHECK(total == 256);

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (d): non-std throws, malformed envelopes, and bad payloads keep the server alive",
          "[pluginsdk][server][adversarial][errors]") {
    auto fs = std::make_shared<AdversarialFS>();
    PipeTestClient client;
    client.startInProcess(fsConfig(fs));
    static_cast<void>(client.sendHello());

    // catch(...) -> Failed.
    client.sendRequest(2, method::stat, Path{.path = "/throw-int"});
    const auto thrown = client.readResponse();
    REQUIRE(thrown.has_value());
    CHECK(thrown->id == 2);
    REQUIRE(thrown->error.has_value());
    CHECK(thrown->error->kind == ErrorKind::Failed);

    // Malformed (non-JSON) payload for a known method -> Failed.
    client.sendRequest(3, method::stat, QByteArray("not json at all"));
    const auto badPayload = client.readResponse();
    REQUIRE(badPayload.has_value());
    REQUIRE(badPayload->error.has_value());
    CHECK(badPayload->error->kind == ErrorKind::Failed);

    // Unreadable envelopes (garbage JSON, missing method, non-whole id) are skipped silently.
    client.sendRaw(checkedFrame(QByteArray("{garbage")));
    client.sendRaw(checkedFrame(QByteArray(R"({"id":5})")));
    client.sendRaw(checkedFrame(QByteArray(R"({"id":5.5,"method":"fs.stat","payload":""})")));
    CHECK_FALSE(client.readResponse(150ms).has_value());

    // Server is still healthy.
    client.sendRequest(6, method::stat, Path{.path = "/after"});
    const auto after = client.readResponse();
    REQUIRE(after.has_value());
    CHECK(after->id == 6);
    CHECK_FALSE(after->error.has_value());

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (e): cancel is fire-and-forget and a cancelled target goes silent after one final",
          "[pluginsdk][server][adversarial][cancel]") {
    auto viewer = std::make_shared<GatedViewer>();
    PipeTestClient client;
    client.startInProcess(
        PluginServerConfig{.id = "com.example.adv-cancel", .displayName = "AdvCancel", .viewer = viewer},
        PluginServerOptions{.keepAliveInterval = 20ms, .maxAutoKeepAlive = 10s});
    static_cast<void>(client.sendHello());

    // Cancel for an id nobody sent: zero frames.
    client.sendRequest(50, method::cancel, Cancel{.id = 4242});
    // Malformed cancel payload: ignored, zero frames, connection stays open.
    client.sendRequest(51, method::cancel, QByteArray(R"({"id":"x"})"));
    CHECK_FALSE(client.readResponse(100ms).has_value());

    client.sendRequest(2, method::viewerRender, ViewFile{.path = "/blocked"});
    REQUIRE(viewer->entered.wait());
    // Wait for at least one automatic keep-alive so the heartbeat is demonstrably armed.
    const auto heartbeat = client.readResponse(1s);
    REQUIRE(heartbeat.has_value());
    CHECK(heartbeat->id == 2);
    CHECK_FALSE(heartbeat->isFinal);

    client.sendRequest(99, method::cancel, Cancel{.id = 2});
    std::vector<Response> afterCancel;
    while (const auto frame = client.readResponse(250ms)) {
        afterCancel.push_back(*frame);
    }
    // Allow heartbeats already in the pipe before cancel landed, but exactly one final,
    // it is Cancelled, it is the last frame, and nothing for id 99.
    REQUIRE_FALSE(afterCancel.empty());
    std::size_t finals = 0;
    for (const auto &frame : afterCancel) {
        CHECK(frame.id == 2);
        if (frame.isFinal) {
            ++finals;
        }
    }
    CHECK(finals == 1);
    CHECK(afterCancel.back().isFinal);
    REQUIRE(afterCancel.back().error.has_value());
    CHECK(afterCancel.back().error->kind == ErrorKind::Cancelled);

    // Cancel after completion: zero frames.
    client.sendRequest(100, method::cancel, Cancel{.id = 2});
    CHECK_FALSE(client.readResponse(100ms).has_value());

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (f): HostServices::log writes to stderr only and never to the wire",
          "[pluginsdk][server][adversarial][stderr]") {
    int errPipe[2]{-1, -1};
    REQUIRE(::pipe2(errPipe, O_CLOEXEC | O_NONBLOCK) == 0);
    const int savedStderr = ::dup(STDERR_FILENO);
    REQUIRE(savedStderr >= 0);
    REQUIRE(::dup2(errPipe[1], STDERR_FILENO) == STDERR_FILENO);

    std::vector<Response> frames;
    int exitCode = -1;
    {
        auto fs = std::make_shared<AdversarialFS>();
        PipeTestClient client;
        client.startInProcess(fsConfig(fs));
        static_cast<void>(client.sendHello());
        client.sendRequest(2, method::stat, Path{.path = "/log"});
        frames = client.readAllFor(2);
        CHECK_FALSE(client.readResponse(100ms).has_value());
        exitCode = client.finish();
    }

    static_cast<void>(::dup2(savedStderr, STDERR_FILENO));
    ::close(savedStderr);
    ::close(errPipe[1]);
    std::string captured;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(errPipe[0], buf, sizeof buf);
        if (n <= 0) {
            break;
        }
        captured.append(buf, static_cast<std::size_t>(n));
    }
    ::close(errPipe[0]);

    CHECK(exitCode == 0);
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].isFinal);
    CHECK_FALSE(frames[0].error.has_value());
    CHECK(captured.find("[tc4-plugin:error] adversarial-stderr-marker") != std::string::npos);
    // The marker never appears on the wire.
    REQUIRE(frames[0].payload.has_value());
    CHECK_FALSE(frames[0].payload->contains("adversarial-stderr-marker"));
}

TEST_CASE("adversarial (h): a non-empty HostHello missing any required field is refused",
          "[pluginsdk][server][adversarial][hello]") {
    auto viewer = std::make_shared<GatedViewer>();
    viewer->release.notify();
    PipeTestClient client;
    client.startInProcess(
        PluginServerConfig{.id = "com.example.adv-hello", .displayName = "AdvHello", .viewer = viewer});

    const QJsonObject full{{"hostVersion", "1.0.0"},
                           {"minimumSDKVersion", kMinimumSdkVersion},
                           {"sdkVersion", kSdkVersion},
                           {"services", hostsvc::singleReplyKeepAlive}};
    int id = 10;
    for (const char *drop : {"hostVersion", "minimumSDKVersion", "sdkVersion", "services"}) {
        QJsonObject partial = full;
        partial.remove(QLatin1String(drop));
        client.sendRequest(id, method::hello, rawJson(partial));
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK(reply->id == id);
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::Failed);
        ++id;
    }
    // Wrong types are refused too.
    QJsonObject wrongType = full;
    wrongType.insert(QLatin1String("services"), "1");
    client.sendRequest(id++, method::hello, rawJson(wrongType));
    REQUIRE(client.readResponse()->error.has_value());

    // A complete hello still succeeds afterwards.
    client.sendRequest(id++, method::hello, rawJson(full));
    const auto ok = client.readResponse();
    REQUIRE(ok.has_value());
    CHECK_FALSE(ok->error.has_value());

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (keep-alive): quick and streaming methods never emit automatic keep-alives",
          "[pluginsdk][server][adversarial][keepalive]") {
    auto fs = std::make_shared<AdversarialFS>();
    PipeTestClient client;
    client.startInProcess(fsConfig(fs),
                          PluginServerOptions{.keepAliveInterval = 15ms, .maxAutoKeepAlive = 10s});
    static_cast<void>(client.sendHello());

    // fs.stat is a quick method: blocked for ~150 ms with a 15 ms interval -> zero keep-alives.
    client.sendRequest(2, method::stat, Path{.path = "/blocked"});
    REQUIRE(fs->blockedEntered.wait());
    std::this_thread::sleep_for(150ms);
    fs->blockedRelease.notify();
    const auto statFrames = client.readAllFor(2);
    REQUIRE(statFrames.size() == 1);
    CHECK(statFrames[0].isFinal);
    CHECK_FALSE(statFrames[0].error.has_value());

    CHECK(client.finish() == 0);

    // fs.list is a streaming method: blocked -> zero empty keep-alive chunks before data.
    auto fs2 = std::make_shared<AdversarialFS>();
    PipeTestClient client2;
    client2.startInProcess(fsConfig(fs2),
                           PluginServerOptions{.keepAliveInterval = 15ms, .maxAutoKeepAlive = 10s});
    static_cast<void>(client2.sendHello());
    client2.sendRequest(2, method::list, Path{.path = "/blocked"});
    REQUIRE(fs2->blockedEntered.wait());
    CHECK_FALSE(client2.readResponse(150ms).has_value());
    fs2->blockedRelease.notify();
    const auto listFrames = client2.readAllFor(2);
    REQUIRE(listFrames.size() == 2);
    REQUIRE(listFrames[0].payload.has_value());
    CHECK(listFrames[1].isFinal);
    CHECK(client2.finish() == 0);
}

TEST_CASE("adversarial (keep-alive): plugin report() inside the budget extends automatic keep-alives",
          "[pluginsdk][server][adversarial][keepalive]") {
    auto viewer = std::make_shared<GatedViewer>();
    viewer->reportOnce = true;
    PipeTestClient client;
    client.startInProcess(
        PluginServerConfig{.id = "com.example.adv-ka", .displayName = "AdvKA", .viewer = viewer},
        PluginServerOptions{.keepAliveInterval = 40ms, .maxAutoKeepAlive = 150ms});
    static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive));

    const auto started = std::chrono::steady_clock::now();
    client.sendRequest(2, method::viewerRender, ViewFile{.path = "/blocked"});
    REQUIRE(viewer->entered.wait());

    // Two automatic heartbeats (~40 ms, ~80 ms), then plugin activity well inside the 150 ms cap.
    for (int i = 0; i < 2; ++i) {
        const auto heartbeat = client.readResponse(1s);
        REQUIRE(heartbeat.has_value());
        CHECK_FALSE(heartbeat->isFinal);
        CHECK_FALSE(heartbeat->payload.has_value());
    }
    viewer->reportTrigger.notify();

    std::vector<Response> after;
    auto lastHeartbeatAt = started;
    while (const auto frame = client.readResponse(250ms)) {
        after.push_back(*frame);
        if (!frame->payload) {
            lastHeartbeatAt = std::chrono::steady_clock::now();
        }
    }
    REQUIRE_FALSE(after.empty());
    REQUIRE(after.front().payload.has_value()); // the report() progress frame
    std::size_t emptyHeartbeats = 0;
    for (const auto &frame : after) {
        CHECK(frame.id == 2);
        CHECK_FALSE(frame.isFinal);
        if (!frame.payload) {
            ++emptyHeartbeats;
        }
    }
    CHECK(emptyHeartbeats >= 2);
    // Without the reset no automatic heartbeat may be sent at or after 150 ms from start.
    CHECK(lastHeartbeatAt - started > 190ms);

    viewer->release.notify();
    const auto finalFrame = client.readResponse();
    REQUIRE(finalFrame.has_value());
    CHECK(finalFrame->isFinal);
    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (queue): a poisoned writer refuses writeChunk and commitWrite but aborts cleanly",
          "[pluginsdk][server][adversarial][queue]") {
    auto fs = std::make_shared<AdversarialFS>();
    PipeTestClient client;
    client.startInProcess(fsConfig(fs),
                          PluginServerOptions{.maxConcurrentRequests = 1, .maxQueuedBytes = 64});
    static_cast<void>(client.sendHello());

    const auto w = openHandle(client, 2, method::openWrite, encodePayload(OpenWrite{.path = "/p"}));

    // Occupy the single worker, queue one request, then overflow with a writeChunk.
    client.sendRequest(3, method::stat, Path{.path = "/blocked"});
    REQUIRE(fs->blockedEntered.wait());
    client.sendRequest(4, method::stat, Path{.path = "/queued"});
    client.sendRequest(5, method::writeChunk, WriteChunk{.handle = w, .data = QByteArray(100, 'q')});
    const auto rejected = client.readResponse();
    REQUIRE(rejected.has_value());
    CHECK(rejected->id == 5);
    REQUIRE(rejected->error.has_value());
    CHECK(rejected->error->kind == ErrorKind::Failed);

    // Inline cancel still reaches the queued request while the worker is busy.
    client.sendRequest(98, method::cancel, Cancel{.id = 4});
    static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive | hostsvc::requestCancellation, 97));
    fs->blockedRelease.notify();
    const auto settled = client.collectUntilFinal({3, 4});
    REQUIRE(settled.contains(4));
    REQUIRE(settled.at(4).back().error.has_value());
    CHECK(settled.at(4).back().error->kind == ErrorKind::Cancelled);

    client.sendRequest(6, method::writeChunk, WriteChunk{.handle = w, .data = "small"});
    const auto writeAfter = client.readResponse();
    REQUIRE(writeAfter.has_value());
    REQUIRE(writeAfter->error.has_value());
    CHECK(writeAfter->error->kind == ErrorKind::Failed);

    client.sendRequest(7, method::commitWrite, Handle{.handle = w});
    const auto commitAfter = client.readResponse();
    REQUIRE(commitAfter.has_value());
    REQUIRE(commitAfter->error.has_value());
    CHECK(commitAfter->error->kind == ErrorKind::Failed);

    client.sendRequest(8, method::abortWrite, Handle{.handle = w});
    const auto aborted = client.readResponse();
    REQUIRE(aborted.has_value());
    CHECK_FALSE(aborted->error.has_value());
    CHECK(fs->aborts.load() == 1);

    CHECK(client.finish() == 0);
}

TEST_CASE("adversarial (framing): clean EOF exits 0; truncated body and out-of-range headers exit 1",
          "[pluginsdk][server][adversarial][framing]") {
    {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{.id = "com.example.eof0", .displayName = "Eof0"});
        CHECK(client.finish() == 0);
    }
    {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{.id = "com.example.eof1", .displayName = "Eof1"});
        static_cast<void>(client.sendHello());
        CHECK(client.finish() == 0);
    }
    // Header announces 10 bytes; only 5 arrive before EOF.
    {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{.id = "com.example.trunc", .displayName = "Trunc"});
        client.sendRaw(QByteArray("\x00\x00\x00\x0A" "12345", 9));
        CHECK(client.finish() == 1);
    }
    // 64 MiB + 1 and 0xFFFFFFFF headers are refused immediately (stdin left open: no EOF needed).
    for (const QByteArray &header :
         {QByteArray("\x04\x00\x00\x01", 4), QByteArray("\xFF\xFF\xFF\xFF", 4)}) {
        PipeTestClient client;
        client.startInProcess(PluginServerConfig{.id = "com.example.huge", .displayName = "Huge"});
        client.sendRaw(header);
        const auto started = std::chrono::steady_clock::now();
        CHECK(client.waitServer() == 1);
        CHECK(std::chrono::steady_clock::now() - started < 2s);
    }
}

#ifdef TC4_SAMPLE_MEMORYFS_BUNDLE_DIR
TEST_CASE("adversarial (bundle): MemoryFS.tc4lplugin holds exactly manifest + 0755 executable",
          "[pluginsdk][server][adversarial][bundle]") {
    namespace stdfs = std::filesystem;
    const stdfs::path root(TC4_SAMPLE_MEMORYFS_BUNDLE_DIR);
    std::vector<std::string> files;
    for (const auto &entry : stdfs::recursive_directory_iterator(root)) {
        REQUIRE_FALSE(entry.is_symlink());
        if (entry.is_regular_file()) {
            files.push_back(stdfs::relative(entry.path(), root).generic_string());
        } else {
            REQUIRE(entry.is_directory());
        }
    }
    std::sort(files.begin(), files.end());
    CHECK(files == std::vector<std::string>{"Contents/Linux/SamplePluginMemoryFS",
                                            "Contents/Resources/manifest.json"});
    const auto perms = stdfs::status(root / "Contents/Linux/SamplePluginMemoryFS").permissions();
    CHECK((perms & stdfs::perms::all) ==
          (stdfs::perms::owner_all | stdfs::perms::group_read | stdfs::perms::group_exec |
           stdfs::perms::others_read | stdfs::perms::others_exec));
}
#endif
