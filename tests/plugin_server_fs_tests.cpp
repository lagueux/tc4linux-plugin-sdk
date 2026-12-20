#include "pipe_test_client.hpp"
#include "tc4/pluginsdk/pluginsdk.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {
using namespace tc4::pluginsdk;
using namespace tc4::pluginsdk::testutil;

struct SharedFSState {
    std::mutex mutex;
    std::map<std::string, QByteArray> files{{"/data.bin", QByteArray("0123456789ABCDEF")}};
    std::set<std::string> dirs{"/", "/multi", "/empty"};
    bool failNextCommit = false;
    bool oversizeRead = false;
    int connectCount = 0;
    bool failNextConnect = false;
    bool disconnected = false;
    int abortedCount = 0;
    int closedReadCount = 0;
};

class ShortReadStream final : public PluginReadStream {
  public:
    ShortReadStream(QByteArray data, std::uint64_t offset, std::shared_ptr<SharedFSState> state)
        : data_(std::move(data)),
          offset_(static_cast<qsizetype>(
              std::min<std::uint64_t>(offset, static_cast<std::uint64_t>(data_.size())))),
          state_(std::move(state)) {}

    QByteArray read(int maxBytes, HostServices & /*services*/) override {
        {
            const std::scoped_lock lock(state_->mutex);
            if (state_->oversizeRead) {
                return QByteArray(static_cast<qsizetype>(maxBytes) + 1, 'X');
            }
        }
        const qsizetype take =
            std::min({static_cast<qsizetype>(maxBytes), qsizetype{3}, data_.size() - offset_});
        if (take <= 0) {
            return {};
        }
        QByteArray chunk = data_.mid(offset_, take);
        offset_ += take;
        return chunk;
    }

    void close() override {
        const std::scoped_lock lock(state_->mutex);
        ++state_->closedReadCount;
    }

  private:
    QByteArray data_;
    qsizetype offset_ = 0;
    std::shared_ptr<SharedFSState> state_;
};

class StagedWriteStream final : public PluginWriteStream {
  public:
    StagedWriteStream(std::string path, QByteArray initial, std::shared_ptr<SharedFSState> state)
        : path_(std::move(path)), buf_(std::move(initial)), state_(std::move(state)) {}

    void write(const QByteArray &data, HostServices & /*services*/) override { buf_.append(data); }

    void commit(HostServices & /*services*/) override {
        const std::scoped_lock lock(state_->mutex);
        if (state_->failNextCommit) {
            state_->failNextCommit = false;
            throw PluginError(ErrorKind::Failed, "disk full");
        }
        state_->files[path_] = buf_;
    }

    void abort() override {
        const std::scoped_lock lock(state_->mutex);
        ++state_->abortedCount;
    }

  private:
    std::string path_;
    QByteArray buf_;
    std::shared_ptr<SharedFSState> state_;
};

class FullTestFS final : public FileSystemPlugin,
                         public WritableFileSystem,
                         public DeletableFileSystem,
                         public DirectoryCreatingFileSystem,
                         public RenamableFileSystem,
                         public ResumableFileSystem {
  public:
    explicit FullTestFS(std::shared_ptr<SharedFSState> state) : state_(std::move(state)) {}

    void connect(HostServices & /*services*/) override {
        const std::scoped_lock lock(state_->mutex);
        ++state_->connectCount;
        if (state_->failNextConnect) {
            state_->failNextConnect = false;
            throw PluginError(ErrorKind::Failed, "connect failed");
        }
    }

    void disconnect() override {
        const std::scoped_lock lock(state_->mutex);
        state_->disconnected = true;
    }

    void list(const std::string &path,
              const EntryBatchSink &sink,
              HostServices & /*services*/) override {
        if (path == "/multi") {
            // Empty intermediate batch must be skipped by PluginServer.
            static_cast<void>(sink({}));
            static_cast<void>(sink({Entry{.name = "a.txt", .isDirectory = false, .size = 1},
                                    Entry{.name = "b.txt", .isDirectory = false, .size = 2}}));
            static_cast<void>(sink({}));
            static_cast<void>(sink({Entry{.name = "c.txt", .isDirectory = false, .size = 3}}));
            return;
        }
        if (path == "/empty") {
            return;
        }
        throw PluginError(ErrorKind::NotFound, path);
    }

    Entry stat(const std::string &path, HostServices & /*services*/) override {
        const std::scoped_lock lock(state_->mutex);
        if (const auto found = state_->files.find(path); found != state_->files.end()) {
            return Entry{.name = path, .isDirectory = false, .size = found->second.size()};
        }
        if (state_->dirs.contains(path)) {
            return Entry{.name = path, .isDirectory = true};
        }
        throw PluginError(ErrorKind::NotFound, path);
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t offset, HostServices & /*services*/) override {
        QByteArray data;
        {
            const std::scoped_lock lock(state_->mutex);
            const auto found = state_->files.find(path);
            if (found == state_->files.end()) {
                throw PluginError(ErrorKind::NotFound, path);
            }
            data = found->second;
        }
        return std::make_unique<ShortReadStream>(std::move(data), offset, state_);
    }

    std::unique_ptr<PluginWriteStream> openWrite(const std::string &path,
                                                 std::optional<std::uint64_t> resumeAt,
                                                 HostServices & /*services*/) override {
        QByteArray prefix;
        if (resumeAt) {
            const std::scoped_lock lock(state_->mutex);
            if (const auto found = state_->files.find(path); found != state_->files.end()) {
                prefix = found->second.left(static_cast<qsizetype>(*resumeAt));
            }
        }
        return std::make_unique<StagedWriteStream>(path, std::move(prefix), state_);
    }

    void remove(const std::string &path, bool isDirectory, HostServices &services) override {
        static_cast<void>(services.report(Progress{.source = path, .percent = 50}));
        const std::scoped_lock lock(state_->mutex);
        if (isDirectory) {
            if (state_->dirs.erase(path) == 0) {
                throw PluginError(ErrorKind::NotFound, path);
            }
        } else {
            if (state_->files.erase(path) == 0) {
                throw PluginError(ErrorKind::NotFound, path);
            }
        }
    }

    void makeDirectory(const std::string &path, HostServices & /*services*/) override {
        const std::scoped_lock lock(state_->mutex);
        if (state_->dirs.contains(path)) {
            throw PluginError(ErrorKind::AlreadyExists, path);
        }
        state_->dirs.insert(path);
    }

    void rename(const std::string &path,
                const std::string &newPath,
                bool copy,
                HostServices & /*services*/) override {
        const std::scoped_lock lock(state_->mutex);
        const auto found = state_->files.find(path);
        if (found == state_->files.end()) {
            throw PluginError(ErrorKind::NotFound, path);
        }
        state_->files[newPath] = found->second;
        if (!copy) {
            state_->files.erase(found);
        }
    }

    DestinationProbe probe(const std::string &path, HostServices & /*services*/) override {
        if (path == "/absent") {
            return DestinationProbe::absent();
        }
        if (path == "/exists") {
            return DestinationProbe::exists();
        }
        if (path == "/resumable") {
            return DestinationProbe::existsResumable(42);
        }
        return DestinationProbe::unknown();
    }

  private:
    std::shared_ptr<SharedFSState> state_;
};

class ReadOnlyFS final : public FileSystemPlugin {
  public:
    void list(const std::string & /*path*/, const EntryBatchSink & /*emit*/, HostServices & /*services*/) override {}
    Entry stat(const std::string & /*path*/, HostServices & /*services*/) override {
        return Entry{.name = "ro.txt", .isDirectory = false, .size = 0};
    }
    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t /*offset*/, HostServices & /*services*/) override {
        throw PluginError(ErrorKind::NotFound, path);
    }
};

class SerializedWriteFS final : public FileSystemPlugin, public WritableFileSystem {
  public:
    struct Shared {
        std::mutex mutex;
        std::vector<std::string> events;
        Signal firstEntered;
        Signal releaseFirst;
        bool gateFirst = true;
    };

    class Stream final : public PluginWriteStream {
      public:
        explicit Stream(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}

        void write(const QByteArray &data, HostServices & /*services*/) override {
            bool shouldGate = false;
            {
                const std::scoped_lock lock(shared_->mutex);
                shared_->events.push_back("write-start:" + data.toStdString());
                if (shared_->gateFirst) {
                    shared_->gateFirst = false;
                    shouldGate = true;
                }
            }
            if (shouldGate) {
                shared_->firstEntered.notify();
                static_cast<void>(shared_->releaseFirst.wait());
            }
            const std::scoped_lock lock(shared_->mutex);
            shared_->events.push_back("write-end:" + data.toStdString());
        }

        void commit(HostServices & /*services*/) override {
            const std::scoped_lock lock(shared_->mutex);
            shared_->events.push_back("commit");
        }

        void abort() override {
            const std::scoped_lock lock(shared_->mutex);
            shared_->events.push_back("abort");
        }

      private:
        std::shared_ptr<Shared> shared_;
    };

    explicit SerializedWriteFS(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}

    void list(const std::string & /*path*/, const EntryBatchSink & /*emit*/, HostServices & /*services*/) override {}
    Entry stat(const std::string &path, HostServices & /*services*/) override {
        throw PluginError(ErrorKind::NotFound, path);
    }
    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t /*offset*/, HostServices & /*services*/) override {
        throw PluginError(ErrorKind::NotFound, path);
    }
    std::unique_ptr<PluginWriteStream> openWrite(const std::string & /*path*/,
                                                 std::optional<std::uint64_t> /*resumeAt*/,
                                                 HostServices & /*services*/) override {
        return std::make_unique<Stream>(shared_);
    }

  private:
    std::shared_ptr<Shared> shared_;
};

class CancelRaceFS final : public FileSystemPlugin, public WritableFileSystem {
  public:
    Signal connectEntered;
    Signal connectRelease;
    Signal openEntered;
    Signal openRelease;
    Signal commitEntered;
    Signal commitRelease;
    std::atomic<int> closedReads{0};
    std::atomic<int> abortedWrites{0};
    std::atomic<bool> blockConnect{false};

    class ReadStream final : public PluginReadStream {
      public:
        explicit ReadStream(std::atomic<int> &counter) : counter_(counter) {}
        QByteArray read(int /*maxBytes*/, HostServices & /*services*/) override { return {}; }
        void close() override { counter_.fetch_add(1); }

      private:
        std::atomic<int> &counter_;
    };

    class WriteStream final : public PluginWriteStream {
      public:
        WriteStream(CancelRaceFS &parent) : parent_(parent) {}
        void write(const QByteArray & /*data*/, HostServices & /*services*/) override {}
        void commit(HostServices &services) override {
            parent_.commitEntered.notify();
            // Wait until method::cancel has been processed by PluginServer, then succeed cleanly.
            Signal never;
            static_cast<void>(never.wait(services.stopToken()));
        }
        void abort() override { parent_.abortedWrites.fetch_add(1); }

      private:
        CancelRaceFS &parent_;
    };

    void connect(HostServices & /*services*/) override {
        if (blockConnect.load()) {
            connectEntered.notify();
            static_cast<void>(connectRelease.wait());
        }
    }

    void list(const std::string & /*path*/, const EntryBatchSink & /*emit*/, HostServices & /*services*/) override {}
    Entry stat(const std::string &path, HostServices & /*services*/) override {
        return Entry{.name = path, .isDirectory = false, .size = 0};
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string & /*path*/, std::uint64_t /*offset*/, HostServices &services) override {
        openEntered.notify();
        // Wait until method::cancel has been processed by PluginServer, then deliberately return
        // a stream so PluginServer must immediately close it with zero handle leak.
        Signal never;
        static_cast<void>(never.wait(services.stopToken()));
        return std::make_unique<ReadStream>(closedReads);
    }

    std::unique_ptr<PluginWriteStream> openWrite(const std::string &path,
                                                 std::optional<std::uint64_t> /*resumeAt*/,
                                                 HostServices &services) override {
        if (path == "/race-open") {
            openEntered.notify();
            Signal never;
            static_cast<void>(never.wait(services.stopToken()));
        }
        return std::make_unique<WriteStream>(*this);
    }
};

} // namespace

TEST_CASE("PluginServer fs.list streams batches, skips empties, and terminates empty dirs cleanly",
          "[pluginsdk][server][fs]") {
    auto state = std::make_shared<SharedFSState>();
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.fs",
        .displayName = "FS",
        .fileSystem = std::make_shared<FullTestFS>(state),
    });
    const Hello hello = client.sendHello();
    CHECK(hello.fileSystemCapabilities ==
          std::optional<int>(fscap::write | fscap::remove | fscap::makeDirectory | fscap::rename |
                             fscap::resume));

    client.sendRequest(2, method::list, Path{.path = "/multi"});
    const auto frames = client.readAllFor(2);
    REQUIRE(frames.size() == 3); // 2 non-empty chunks + 1 final empty frame (empty chunks skipped!)
    CHECK_FALSE(frames[0].isFinal);
    CHECK_FALSE(frames[1].isFinal);
    CHECK(frames[2].isFinal);
    std::vector<std::string> names;
    for (const auto &frame : frames) {
        REQUIRE(frame.payload.has_value());
        const auto batch = decodePayload<Entries>(*frame.payload);
        REQUIRE(batch.has_value());
        for (const auto &entry : batch->entries) {
            names.push_back(entry.name);
        }
    }
    CHECK(names == std::vector<std::string>{"a.txt", "b.txt", "c.txt"});

    client.sendRequest(3, method::list, Path{.path = "/empty"});
    const auto emptyFrames = client.readAllFor(3);
    REQUIRE(emptyFrames.size() == 1);
    CHECK(emptyFrames[0].isFinal);
    const auto emptyBatch = decodePayload<Entries>(*emptyFrames[0].payload);
    REQUIRE(emptyBatch.has_value());
    CHECK(emptyBatch->entries.empty());

    CHECK(client.finish() == 0);
}

TEST_CASE("PluginServer pull read handles offset, short chunks, oversize return, EOF, and idempotent close",
          "[pluginsdk][server][fs]") {
    auto state = std::make_shared<SharedFSState>();
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.fs",
        .displayName = "FS",
        .fileSystem = std::make_shared<FullTestFS>(state),
    });
    static_cast<void>(client.sendHello());

    client.sendRequest(2, method::openRead, OpenRead{.path = "/data.bin", .offset = 5});
    const auto openReply = client.readResponse();
    REQUIRE(openReply.has_value());
    const auto handle = decodePayload<Handle>(*openReply->payload);
    REQUIRE(handle.has_value());

    // maxBytes == 0 -> Failed
    client.sendRequest(3, method::readChunk, ReadChunk{.handle = handle->handle, .maxBytes = 0});
    const auto zeroReply = client.readResponse();
    REQUIRE(zeroReply.has_value());
    REQUIRE(zeroReply->error.has_value());
    CHECK(zeroReply->error->kind == ErrorKind::Failed);

    // Contract (a): plugin returning > maxBytes fails with ErrorKind::Failed
    {
        const std::scoped_lock lock(state->mutex);
        state->oversizeRead = true;
    }
    client.sendRequest(4, method::readChunk, ReadChunk{.handle = handle->handle, .maxBytes = 4});
    const auto oversizeReply = client.readResponse();
    REQUIRE(oversizeReply.has_value());
    REQUIRE(oversizeReply->error.has_value());
    CHECK(oversizeReply->error->kind == ErrorKind::Failed);
    {
        const std::scoped_lock lock(state->mutex);
        state->oversizeRead = false;
    }

    // Read remaining bytes in 3-byte chunks until empty EOF chunk.
    QByteArray collected;
    int reqId = 5;
    for (;;) {
        client.sendRequest(
            reqId++, method::readChunk, ReadChunk{.handle = handle->handle, .maxBytes = 4});
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK_FALSE(reply->error.has_value());
        const auto chunk = decodePayload<Chunk>(*reply->payload);
        REQUIRE(chunk.has_value());
        if (chunk->data.isEmpty()) {
            break;
        }
        collected.append(chunk->data);
    }
    CHECK(collected == "56789ABCDEF");

    // Close + double close (idempotent).
    client.sendRequest(reqId++, method::closeRead, *handle);
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(reqId++, method::closeRead, *handle);
    CHECK_FALSE(client.readResponse()->error.has_value());

    // Subsequent readChunk returns NotFound.
    client.sendRequest(
        reqId++, method::readChunk, ReadChunk{.handle = handle->handle, .maxBytes = 4});
    const auto afterClose = client.readResponse();
    REQUIRE(afterClose.has_value());
    REQUIRE(afterClose->error.has_value());
    CHECK(afterClose->error->kind == ErrorKind::NotFound);

    CHECK(client.finish() == 0);
}

TEST_CASE("PluginServer staged write, resume, failed commit, mutations, probe, and maxOpenHandles",
          "[pluginsdk][server][fs]") {
    auto state = std::make_shared<SharedFSState>();
    PipeTestClient client;
    client.startInProcess(
        PluginServerConfig{.id = "com.example.fs",
                           .displayName = "FS",
                           .fileSystem = std::make_shared<FullTestFS>(state)},
        PluginServerOptions{.maxOpenHandles = 2});
    static_cast<void>(client.sendHello(hostsvc::singleReplyKeepAlive));

    // Staged write: invisible until commit.
    client.sendRequest(2, method::openWrite, OpenWrite{.path = "/new.txt"});
    const auto h1 = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(h1.has_value());
    client.sendRequest(3, method::writeChunk, WriteChunk{.handle = h1->handle, .data = "hello"});
    CHECK_FALSE(client.readResponse()->error.has_value());
    {
        const std::scoped_lock lock(state->mutex);
        CHECK_FALSE(state->files.contains("/new.txt"));
    }
    client.sendRequest(4, method::commitWrite, *h1);
    CHECK_FALSE(client.readResponse()->error.has_value());
    {
        const std::scoped_lock lock(state->mutex);
        CHECK(state->files["/new.txt"] == "hello");
    }

    // Resume write (resumeAt: 3) -> "help!"
    client.sendRequest(5, method::openWrite, OpenWrite{.path = "/new.txt", .resumeAt = 3});
    const auto h2 = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(h2.has_value());
    client.sendRequest(6, method::writeChunk, WriteChunk{.handle = h2->handle, .data = "p!"});
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(7, method::commitWrite, *h2);
    CHECK_FALSE(client.readResponse()->error.has_value());
    {
        const std::scoped_lock lock(state->mutex);
        CHECK(state->files["/new.txt"] == "help!");
    }

    // Failed commit keeps handle registered for abortWrite and rejects further write/commit.
    {
        const std::scoped_lock lock(state->mutex);
        state->failNextCommit = true;
    }
    client.sendRequest(8, method::openWrite, OpenWrite{.path = "/fail.txt"});
    const auto hf = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(hf.has_value());
    client.sendRequest(9, method::commitWrite, *hf);
    const auto failedCommit = client.readResponse();
    REQUIRE(failedCommit.has_value());
    REQUIRE(failedCommit->error.has_value());
    CHECK(failedCommit->error->kind == ErrorKind::Failed);
    CHECK(failedCommit->error->detail == "disk full");

    client.sendRequest(10, method::writeChunk, WriteChunk{.handle = hf->handle, .data = "x"});
    CHECK(client.readResponse()->error->kind == ErrorKind::Failed);
    client.sendRequest(11, method::commitWrite, *hf);
    CHECK(client.readResponse()->error->kind == ErrorKind::Failed);

    client.sendRequest(12, method::abortWrite, *hf);
    CHECK_FALSE(client.readResponse()->error.has_value());
    // Double abortWrite is idempotent.
    client.sendRequest(13, method::abortWrite, *hf);
    CHECK_FALSE(client.readResponse()->error.has_value());
    {
        const std::scoped_lock lock(state->mutex);
        CHECK(state->abortedCount == 1);
    }

    // maxOpenHandles = 2 cap check: third open fails with ErrorKind::Failed.
    client.sendRequest(14, method::openRead, OpenRead{.path = "/data.bin"});
    const auto r1 = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(r1.has_value());
    client.sendRequest(15, method::openRead, OpenRead{.path = "/data.bin"});
    const auto r2 = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(r2.has_value());
    client.sendRequest(16, method::openRead, OpenRead{.path = "/data.bin"});
    const auto r3 = client.readResponse();
    REQUIRE(r3.has_value());
    REQUIRE(r3->error.has_value());
    CHECK(r3->error->kind == ErrorKind::Failed);
    client.sendRequest(17, method::closeRead, *r1);
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(18, method::closeRead, *r2);
    CHECK_FALSE(client.readResponse()->error.has_value());

    // mkdir, rename (copy+move), delete (with keep-alive progress!), and probe (all 4 states).
    client.sendRequest(19, method::makeDirectory, Path{.path = "/dir"});
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(
        20, method::rename, Rename{.path = "/new.txt", .newPath = "/dir/copy.txt", .copy = true});
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(
        21, method::rename, Rename{.path = "/new.txt", .newPath = "/dir/moved.txt", .copy = false});
    CHECK_FALSE(client.readResponse()->error.has_value());

    client.sendRequest(22, method::remove, Delete{.path = "/dir/moved.txt", .isDirectory = false});
    const auto delFrames = client.readAllFor(22);
    REQUIRE(delFrames.size() == 2);
    CHECK_FALSE(delFrames[0].isFinal);
    CHECK(delFrames[1].isFinal);
    CHECK_FALSE(delFrames[1].error.has_value());

    const std::vector<std::pair<std::string, DestinationState>> probes{
        {"/absent", {.state = "absent"}},
        {"/exists", {.state = "exists"}},
        {"/resumable", {.state = "resumable", .offset = 42}},
        {"/unknown", {.state = "unknown"}},
    };
    int reqId = 30;
    for (const auto &[path, expected] : probes) {
        client.sendRequest(reqId++, method::probe, Path{.path = path});
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK(decodePayload<DestinationState>(*reply->payload) == expected);
    }

    CHECK(client.finish() == 0);
    {
        const std::scoped_lock lock(state->mutex);
        CHECK(state->connectCount == 1);
        CHECK(state->disconnected);
    }
}

TEST_CASE("PluginServer per-handle FIFO serializes ops and cancels waiting middle op without stalling",
          "[pluginsdk][server][fs]") {
    auto shared = std::make_shared<SerializedWriteFS::Shared>();
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.fifo",
        .displayName = "FIFO",
        .fileSystem = std::make_shared<SerializedWriteFS>(shared),
    });
    static_cast<void>(client.sendHello());

    client.sendRequest(2, method::openWrite, OpenWrite{.path = "/x"});
    const auto handle = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(handle.has_value());

    // First writeChunk blocks inside stream->write("one").
    client.sendRequest(3, method::writeChunk, WriteChunk{.handle = handle->handle, .data = "one"});
    REQUIRE(shared->firstEntered.wait());

    // Send writeChunk("two") (id 4) then abortWrite (id 5) while id 3 is blocked.
    client.sendRequest(4, method::writeChunk, WriteChunk{.handle = handle->handle, .data = "two"});
    client.sendRequest(5, method::abortWrite, *handle);

    // Cancel the middle waiting op (id 4): must wake immediately, fail Cancelled, and NOT stall id 5!
    client.sendRequest(99, method::cancel, Cancel{.id = 4});
    const auto cancelledMid = client.readResponse();
    REQUIRE(cancelledMid.has_value());
    CHECK(cancelledMid->id == 4);
    REQUIRE(cancelledMid->error.has_value());
    CHECK(cancelledMid->error->kind == ErrorKind::Cancelled);

    // Release id 3; id 5 (abort) runs strictly AFTER id 3 completes.
    shared->releaseFirst.notify();
    const auto settled = client.collectUntilFinal({3, 5});
    REQUIRE(settled.contains(3));
    CHECK_FALSE(settled.at(3).back().error.has_value());
    REQUIRE(settled.contains(5));
    CHECK_FALSE(settled.at(5).back().error.has_value());

    {
        const std::scoped_lock lock(shared->mutex);
        CHECK(shared->events ==
              std::vector<std::string>{"write-start:one", "write-end:one", "abort"});
    }
    CHECK(client.finish() == 0);
}

TEST_CASE("PluginServer read-only FileSystemPlugin refuses all undeclared write methods",
          "[pluginsdk][server][fs]") {
    PipeTestClient client;
    client.startInProcess(PluginServerConfig{
        .id = "com.example.ro",
        .displayName = "RO",
        .fileSystem = std::make_shared<ReadOnlyFS>(),
    });
    const Hello hello = client.sendHello();
    CHECK(hello.fileSystemCapabilities == std::optional<int>(0));

    const std::vector<std::pair<const char *, QByteArray>> calls{
        {method::openWrite, encodePayload(OpenWrite{.path = "/a"})},
        {method::writeChunk, encodePayload(WriteChunk{.handle = 1, .data = "x"})},
        {method::commitWrite, encodePayload(Handle{.handle = 1})},
        {method::abortWrite, encodePayload(Handle{.handle = 1})},
        {method::makeDirectory, encodePayload(Path{.path = "/d"})},
        {method::remove, encodePayload(Delete{.path = "/a", .isDirectory = false})},
        {method::rename, encodePayload(Rename{.path = "/a", .newPath = "/b", .copy = false})},
        {method::probe, encodePayload(Path{.path = "/a"})},
    };
    int id = 2;
    for (const auto &[m, payload] : calls) {
        client.sendRequest(id++, m, payload);
        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::NotSupported);
    }

    CHECK(client.finish() == 0);
}

TEST_CASE("PluginServer handles cancel racing openRead, openWrite, commitWrite, and connect wait",
          "[pluginsdk][server][fs][cancel]") {
    SECTION("cancel racing openRead immediately closes stream with zero handle leak") {
        auto fs = std::make_shared<CancelRaceFS>();
        PipeTestClient client;
        client.startInProcess(
            PluginServerConfig{.id = "com.example.race1", .displayName = "Race1", .fileSystem = fs},
            PluginServerOptions{.maxOpenHandles = 1});
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::openRead, OpenRead{.path = "/a"});
        REQUIRE(fs->openEntered.wait());
        client.sendRequest(99, method::cancel, Cancel{.id = 2});

        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK(reply->id == 2);
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::Cancelled);
        CHECK(fs->closedReads.load() == 1);

        CHECK(client.finish() == 0);
    }

    SECTION("cancel racing openWrite immediately aborts stream with zero handle leak") {
        auto fs = std::make_shared<CancelRaceFS>();
        PipeTestClient client;
        client.startInProcess(
            PluginServerConfig{.id = "com.example.race2", .displayName = "Race2", .fileSystem = fs},
            PluginServerOptions{.maxOpenHandles = 1});
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::openWrite, OpenWrite{.path = "/race-open"});
        REQUIRE(fs->openEntered.wait());
        client.sendRequest(99, method::cancel, Cancel{.id = 2});

        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        REQUIRE(reply->error.has_value());
        CHECK(reply->error->kind == ErrorKind::Cancelled);
        CHECK(fs->abortedWrites.load() == 1);

        CHECK(client.finish() == 0);
    }

    SECTION("cancel racing successful commitWrite still removes handle (never aborts committed stream)") {
        auto fs = std::make_shared<CancelRaceFS>();
        PipeTestClient client;
        client.startInProcess(
            PluginServerConfig{.id = "com.example.race3", .displayName = "Race3", .fileSystem = fs});
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::openWrite, OpenWrite{.path = "/ok"});
        const auto handle = decodePayload<Handle>(*client.readResponse()->payload);
        REQUIRE(handle.has_value());

        client.sendRequest(3, method::commitWrite, *handle);
        REQUIRE(fs->commitEntered.wait());
        client.sendRequest(99, method::cancel, Cancel{.id = 3});

        const auto reply = client.readResponse();
        REQUIRE(reply.has_value());
        CHECK(reply->id == 3);
        // Handle was removed upon commit() succeeding, so EOF cleanup must NOT abort it.
        CHECK(client.finish() == 0);
        CHECK(fs->abortedWrites.load() == 0);
    }

    SECTION("cancellable wait on in-flight connect() wakes immediately and fails Cancelled") {
        auto fs = std::make_shared<CancelRaceFS>();
        fs->blockConnect.store(true);
        PipeTestClient client;
        client.startInProcess(
            PluginServerConfig{.id = "com.example.race4", .displayName = "Race4", .fileSystem = fs});
        static_cast<void>(client.sendHello());

        client.sendRequest(2, method::stat, Path{.path = "/first"});
        REQUIRE(fs->connectEntered.wait());

        // Second request blocks waiting for id 2's connect(); cancel id 3 immediately!
        client.sendRequest(3, method::stat, Path{.path = "/second"});
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
        client.sendRequest(99, method::cancel, Cancel{.id = 3});

        const auto cancelled = client.readResponse();
        REQUIRE(cancelled.has_value());
        CHECK(cancelled->id == 3);
        REQUIRE(cancelled->error.has_value());
        CHECK(cancelled->error->kind == ErrorKind::Cancelled);

        fs->connectRelease.notify();
        const auto first = client.readResponse();
        REQUIRE(first.has_value());
        CHECK(first->id == 2);
        CHECK_FALSE(first->error.has_value());

        CHECK(client.finish() == 0);
    }
}
