// A clean in-memory file-system and content sample plugin built on PluginServer.
// Exercises handshake, capability derivation, streamed listing, pull-based read,
// staged write, mkdir, delete, rename, probe, negotiated keep-alive progress,
// cooperative cancellation, and content fields without external state.

#include "tc4/pluginsdk/pluginsdk.hpp"

#include <QByteArray>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace tc4::pluginsdk;

constexpr int kShortReadChunkBytes = 16;
constexpr int kSlowOpenSteps = 20;
constexpr auto kSlowOpenStepDelay = std::chrono::milliseconds{50};
constexpr int kSlowListBatches = 5;
constexpr auto kSlowListBatchDelay = std::chrono::milliseconds{50};

std::string leafName(const std::string &path) {
    if (path == "/" || path.empty()) {
        return "/";
    }
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool sleepCancellable(std::chrono::milliseconds duration, std::stop_token stopToken) {
    std::mutex mutex;
    std::condition_variable_any cv;
    std::unique_lock lock(mutex);
    return !cv.wait_for(lock, stopToken, duration, [&] { return stopToken.stop_requested(); });
}

class MemoryStore {
  public:
    MemoryStore() {
        directories_.insert("/");
        directories_.insert("/notes");
        files_["/readme.txt"] = QByteArray("This file lives inside a plugin, not on disk.\n");
        files_["/notes/todo.md"] = QByteArray("- prove the wire works\n");
    }

    std::vector<Entry> children(const std::string &path) const {
        const std::scoped_lock lock(mutex_);
        if (!directories_.contains(path)) {
            throw PluginError(ErrorKind::NotFound, path);
        }
        const std::string prefix = (path == "/") ? "/" : (path + "/");
        std::vector<Entry> result;
        for (const auto &dir : directories_) {
            if (dir == path || !dir.starts_with(prefix)) {
                continue;
            }
            const std::string rest = dir.substr(prefix.size());
            if (rest.find('/') == std::string::npos) {
                result.push_back(Entry{.name = rest, .isDirectory = true});
            }
        }
        for (const auto &[filePath, data] : files_) {
            if (!filePath.starts_with(prefix)) {
                continue;
            }
            const std::string rest = filePath.substr(prefix.size());
            if (rest.find('/') == std::string::npos) {
                result.push_back(Entry{.name = rest,
                                       .isDirectory = false,
                                       .size = static_cast<std::int64_t>(data.size()),
                                       .modifiedUnixSeconds = 0.0});
            }
        }
        std::ranges::sort(result, {}, &Entry::name);
        return result;
    }

    Entry stat(const std::string &path) const {
        const std::scoped_lock lock(mutex_);
        if (directories_.contains(path)) {
            return Entry{.name = leafName(path), .isDirectory = true};
        }
        const auto found = files_.find(path);
        if (found == files_.end()) {
            throw PluginError(ErrorKind::NotFound, path);
        }
        return Entry{.name = leafName(path),
                     .isDirectory = false,
                     .size = static_cast<std::int64_t>(found->second.size()),
                     .modifiedUnixSeconds = 0.0};
    }

    QByteArray contents(const std::string &path) const {
        const std::scoped_lock lock(mutex_);
        const auto found = files_.find(path);
        if (found == files_.end()) {
            throw PluginError(ErrorKind::NotFound, path);
        }
        return found->second;
    }

    QByteArray existingPrefix(const std::string &path, std::uint64_t length) const {
        const std::scoped_lock lock(mutex_);
        const auto found = files_.find(path);
        if (found == files_.end()) {
            return {};
        }
        const auto take = static_cast<qsizetype>(
            std::min<std::uint64_t>(length, static_cast<std::uint64_t>(found->second.size())));
        return found->second.left(take);
    }

    void writeFile(const std::string &path, QByteArray data) {
        const std::scoped_lock lock(mutex_);
        files_[path] = std::move(data);
    }

    void makeDirectory(const std::string &path) {
        const std::scoped_lock lock(mutex_);
        if (directories_.contains(path)) {
            throw PluginError(ErrorKind::AlreadyExists, path);
        }
        directories_.insert(path);
    }

    void remove(const std::string &path, bool isDirectory) {
        const std::scoped_lock lock(mutex_);
        if (isDirectory) {
            if (directories_.erase(path) == 0) {
                throw PluginError(ErrorKind::NotFound, path);
            }
        } else {
            if (files_.erase(path) == 0) {
                throw PluginError(ErrorKind::NotFound, path);
            }
        }
    }

    void rename(const std::string &path, const std::string &newPath, bool copy) {
        const std::scoped_lock lock(mutex_);
        const auto found = files_.find(path);
        if (found == files_.end()) {
            throw PluginError(ErrorKind::NotFound, path);
        }
        files_[newPath] = found->second;
        if (!copy) {
            files_.erase(found);
        }
    }

    DestinationProbe probe(const std::string &path) const {
        const std::scoped_lock lock(mutex_);
        const auto found = files_.find(path);
        if (found == files_.end()) {
            return DestinationProbe::absent();
        }
        return DestinationProbe::existsResumable(static_cast<std::uint64_t>(found->second.size()));
    }

  private:
    mutable std::mutex mutex_;
    std::map<std::string, QByteArray> files_;
    std::set<std::string> directories_;
};

// Deliberately returns short 16-byte chunks so hosts exercise pull loops until EOF.
class MemoryReadStream final : public PluginReadStream {
  public:
    MemoryReadStream(QByteArray data, std::uint64_t offset)
        : data_(std::move(data)),
          offset_(static_cast<qsizetype>(
              std::min<std::uint64_t>(offset, static_cast<std::uint64_t>(data_.size())))) {}

    QByteArray read(int maxBytes, HostServices &services) override {
        services.throwIfCancelled();
        const qsizetype take =
            std::min({static_cast<qsizetype>(maxBytes),
                      static_cast<qsizetype>(kShortReadChunkBytes),
                      data_.size() - offset_});
        if (take <= 0) {
            return {};
        }
        QByteArray chunk = data_.mid(offset_, take);
        offset_ += take;
        return chunk;
    }

  private:
    QByteArray data_;
    qsizetype offset_ = 0;
};

// Stages written bytes invisibly and publishes only on commit().
class MemoryWriteStream final : public PluginWriteStream {
  public:
    MemoryWriteStream(std::string path, QByteArray initial, std::shared_ptr<MemoryStore> store)
        : path_(std::move(path)), staged_(std::move(initial)), store_(std::move(store)) {}

    void write(const QByteArray &data, HostServices &services) override {
        services.throwIfCancelled();
        staged_.append(data);
    }

    void commit(HostServices &services) override {
        services.throwIfCancelled();
        store_->writeFile(path_, staged_);
    }

    void abort() override { staged_.clear(); }

  private:
    std::string path_;
    QByteArray staged_;
    std::shared_ptr<MemoryStore> store_;
};

class MemoryFileSystemPlugin final : public FileSystemPlugin,
                                     public WritableFileSystem,
                                     public DeletableFileSystem,
                                     public DirectoryCreatingFileSystem,
                                     public RenamableFileSystem,
                                     public ResumableFileSystem {
  public:
    MemoryFileSystemPlugin() : store_(std::make_shared<MemoryStore>()) {}

    void list(const std::string &path,
              const EntryBatchSink &sink,
              HostServices &services) override {
        if (path == "/slow") {
            for (int index = 1; index <= kSlowListBatches; ++index) {
                if (!sleepCancellable(kSlowListBatchDelay, services.stopToken())) {
                    throw PluginError(ErrorKind::Cancelled, {});
                }
                if (!sink({Entry{.name = "slow-" + std::to_string(index),
                                 .isDirectory = false,
                                 .size = index}})) {
                    throw PluginError(ErrorKind::Cancelled, {});
                }
            }
            return;
        }
        static_cast<void>(sink(store_->children(path)));
    }

    Entry stat(const std::string &path, HostServices &services) override {
        services.throwIfCancelled();
        return store_->stat(path);
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t offset, HostServices &services) override {
        if (path == "/slow.bin") {
            for (int step = 1; step <= kSlowOpenSteps; ++step) {
                if (!sleepCancellable(kSlowOpenStepDelay, services.stopToken())) {
                    throw PluginError(ErrorKind::Cancelled, {});
                }
                const Progress progress{.source = path,
                                        .bytesTransferred = step,
                                        .totalBytes = kSlowOpenSteps,
                                        .percent = (step * 100) / kSlowOpenSteps};
                if (!services.report(progress)) {
                    throw PluginError(ErrorKind::Cancelled, {});
                }
            }
            return std::make_unique<MemoryReadStream>(QByteArray("slow but complete\n"), offset);
        }
        return std::make_unique<MemoryReadStream>(store_->contents(path), offset);
    }

    std::unique_ptr<PluginWriteStream> openWrite(const std::string &path,
                                                 std::optional<std::uint64_t> resumeAt,
                                                 HostServices &services) override {
        services.throwIfCancelled();
        const QByteArray initial = resumeAt ? store_->existingPrefix(path, *resumeAt) : QByteArray{};
        return std::make_unique<MemoryWriteStream>(path, initial, store_);
    }

    void remove(const std::string &path, bool isDirectory, HostServices &services) override {
        services.throwIfCancelled();
        store_->remove(path, isDirectory);
    }

    void makeDirectory(const std::string &path, HostServices &services) override {
        services.throwIfCancelled();
        store_->makeDirectory(path);
    }

    void rename(const std::string &path,
                const std::string &newPath,
                bool copy,
                HostServices &services) override {
        services.throwIfCancelled();
        store_->rename(path, newPath, copy);
    }

    DestinationProbe probe(const std::string &path, HostServices &services) override {
        services.throwIfCancelled();
        return store_->probe(path);
    }

  private:
    std::shared_ptr<MemoryStore> store_;
};

class MemoryContentProvider final : public ContentProvider {
  public:
    std::vector<FieldDescriptor> fields() const override {
        return {FieldDescriptor{
            .id = {.value = "memoryfs.name"}, .displayName = "Name", .kind = FieldKind::Text}};
    }

    std::optional<FieldValue>
    value(const FieldId &field, const std::string &filePath, HostServices &services) override {
        services.throwIfCancelled();
        if (field.value != "memoryfs.name") {
            return std::nullopt;
        }
        const std::string name = leafName(filePath);
        if (name == "fails") {
            throw PluginError(ErrorKind::Failed, "cannot read this file");
        }
        if (name == "blank") {
            return std::nullopt;
        }
        return Text{.value = name};
    }
};

} // namespace

int main() {
    PluginServer server(PluginServerConfig{
        .id = "com.tc4linux.sample.memoryfs",
        .displayName = "Memory File System (sample)",
        .fileSystem = std::make_shared<MemoryFileSystemPlugin>(),
        .content = std::make_shared<MemoryContentProvider>(),
    });
    return server.run();
}
