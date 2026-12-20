#pragma once

#include "tc4/pluginsdk/host_services.hpp"
#include "tc4/pluginsdk/payloads.hpp"

#include <QByteArray>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tc4::pluginsdk {

// Typed result for ResumableFileSystem::probe().
struct DestinationProbe {
    enum class Kind : std::uint8_t { Absent, Exists, ExistsResumable, Unknown };

    Kind kind = Kind::Unknown;
    std::optional<std::uint64_t> offset = std::nullopt; // set iff kind == ExistsResumable

    [[nodiscard]] static DestinationProbe absent() noexcept;
    [[nodiscard]] static DestinationProbe exists() noexcept;
    [[nodiscard]] static DestinationProbe existsResumable(std::uint64_t offset) noexcept;
    [[nodiscard]] static DestinationProbe unknown() noexcept;
    [[nodiscard]] DestinationState toWire() const;

    friend bool operator==(const DestinationProbe &, const DestinationProbe &) = default;
};

// Pull-based open file reader (SDK 2).
class PluginReadStream {
  public:
    PluginReadStream() = default;
    virtual ~PluginReadStream() = default;
    PluginReadStream(const PluginReadStream &) = delete;
    PluginReadStream &operator=(const PluginReadStream &) = delete;
    PluginReadStream(PluginReadStream &&) = delete;
    PluginReadStream &operator=(PluginReadStream &&) = delete;

    // Return at most maxBytes (validated 1..kMaxChunkBytes). Empty QByteArray signals EOF.
    // Returning more than maxBytes is a contract violation and fails the request.
    virtual QByteArray read(int maxBytes, HostServices &services) = 0;
    virtual void close() {}
};

// Staged open file writer (SDK 2): bytes remain invisible until commit() and vanish on abort().
class PluginWriteStream {
  public:
    PluginWriteStream() = default;
    virtual ~PluginWriteStream() = default;
    PluginWriteStream(const PluginWriteStream &) = delete;
    PluginWriteStream &operator=(const PluginWriteStream &) = delete;
    PluginWriteStream(PluginWriteStream &&) = delete;
    PluginWriteStream &operator=(PluginWriteStream &&) = delete;

    virtual void write(const QByteArray &data, HostServices &services) = 0;
    virtual void commit(HostServices &services) = 0;
    virtual void abort() {}
};

// Callback receiving streamed directory batches. Returns false once cancelled or pipe broken.
using EntryBatchSink = std::function<bool(std::vector<Entry>)>;

// Read-only file-system plugin core (WFX equivalent).
// Adopt any combination of the 5 opt-in capability traits below to enable writes/mutations/resume;
// handshake capability bits are derived automatically via fileSystemCapabilitiesOf().
class FileSystemPlugin {
  public:
    FileSystemPlugin() = default;
    virtual ~FileSystemPlugin() = default;
    FileSystemPlugin(const FileSystemPlugin &) = delete;
    FileSystemPlugin &operator=(const FileSystemPlugin &) = delete;
    FileSystemPlugin(FileSystemPlugin &&) = delete;
    FileSystemPlugin &operator=(FileSystemPlugin &&) = delete;

    // Called lazily (single-flight) on the first fs.* request; retries if an earlier call threw.
    virtual void connect(HostServices &services) { static_cast<void>(services); }
    // Called once during clean shutdown if connect() succeeded, after draining requests & handles.
    virtual void disconnect() {}

    virtual void list(const std::string &path,
                      const EntryBatchSink &sink,
                      HostServices &services) = 0;
    virtual Entry stat(const std::string &path, HostServices &services) = 0;
    virtual std::unique_ptr<PluginReadStream> openRead(const std::string &path,
                                                       std::uint64_t offset,
                                                       HostServices &services) = 0;
};

// Opt-in capability trait: fs.openWrite / fs.writeChunk / fs.commitWrite / fs.abortWrite (fscap::write).
class WritableFileSystem {
  public:
    WritableFileSystem() = default;
    virtual ~WritableFileSystem() = default;
    WritableFileSystem(const WritableFileSystem &) = delete;
    WritableFileSystem &operator=(const WritableFileSystem &) = delete;
    WritableFileSystem(WritableFileSystem &&) = delete;
    WritableFileSystem &operator=(WritableFileSystem &&) = delete;

    virtual std::unique_ptr<PluginWriteStream> openWrite(const std::string &path,
                                                         std::optional<std::uint64_t> resumeAt,
                                                         HostServices &services) = 0;
};

// Opt-in capability trait: fs.delete (fscap::remove).
class DeletableFileSystem {
  public:
    DeletableFileSystem() = default;
    virtual ~DeletableFileSystem() = default;
    DeletableFileSystem(const DeletableFileSystem &) = delete;
    DeletableFileSystem &operator=(const DeletableFileSystem &) = delete;
    DeletableFileSystem(DeletableFileSystem &&) = delete;
    DeletableFileSystem &operator=(DeletableFileSystem &&) = delete;

    virtual void remove(const std::string &path, bool isDirectory, HostServices &services) = 0;
};

// Opt-in capability trait: fs.mkdir (fscap::makeDirectory).
class DirectoryCreatingFileSystem {
  public:
    DirectoryCreatingFileSystem() = default;
    virtual ~DirectoryCreatingFileSystem() = default;
    DirectoryCreatingFileSystem(const DirectoryCreatingFileSystem &) = delete;
    DirectoryCreatingFileSystem &operator=(const DirectoryCreatingFileSystem &) = delete;
    DirectoryCreatingFileSystem(DirectoryCreatingFileSystem &&) = delete;
    DirectoryCreatingFileSystem &operator=(DirectoryCreatingFileSystem &&) = delete;

    virtual void makeDirectory(const std::string &path, HostServices &services) = 0;
};

// Opt-in capability trait: fs.rename (fscap::rename).
class RenamableFileSystem {
  public:
    RenamableFileSystem() = default;
    virtual ~RenamableFileSystem() = default;
    RenamableFileSystem(const RenamableFileSystem &) = delete;
    RenamableFileSystem &operator=(const RenamableFileSystem &) = delete;
    RenamableFileSystem(RenamableFileSystem &&) = delete;
    RenamableFileSystem &operator=(RenamableFileSystem &&) = delete;

    virtual void rename(const std::string &path,
                        const std::string &newPath,
                        bool copy,
                        HostServices &services) = 0;
};

// Opt-in capability trait: fs.probe (fscap::resume).
class ResumableFileSystem {
  public:
    ResumableFileSystem() = default;
    virtual ~ResumableFileSystem() = default;
    ResumableFileSystem(const ResumableFileSystem &) = delete;
    ResumableFileSystem &operator=(const ResumableFileSystem &) = delete;
    ResumableFileSystem(ResumableFileSystem &&) = delete;
    ResumableFileSystem &operator=(ResumableFileSystem &&) = delete;

    virtual DestinationProbe probe(const std::string &path, HostServices &services) = 0;
};

// Derives handshake fscap bits from the opt-in traits implemented by plugin.
[[nodiscard]] int fileSystemCapabilitiesOf(const FileSystemPlugin &plugin) noexcept;

} // namespace tc4::pluginsdk
