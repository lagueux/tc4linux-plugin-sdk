#pragma once

#include "tc4/pluginsdk/content.hpp"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The method payloads of the published wire (`PluginPayload` on the mac),
// each its own JSON document. Kept small and explicit so both sides stay
// readable. Dates cross as Swift's plain JSONEncoder writes them — seconds
// since 2001-01-01 — and bytes as base64.
namespace tc4::pluginsdk {

namespace viewopt {
inline constexpr int wrapText = 1 << 0;
inline constexpr int fitToWindow = 1 << 1;
inline constexpr int fitLargerOnly = 1 << 2;
inline constexpr int center = 1 << 3;
inline constexpr int quickView = 1 << 4;
} // namespace viewopt

enum class ViewerPriority : std::uint8_t { Decline = 0, Fallback = 1, Preferred = 2, Force = 3 };

struct ViewFile {
    std::string path;
    QByteArray prefix = {};
    int options = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ViewFile> fromJson(const QJsonObject &object);
    friend bool operator==(const ViewFile &, const ViewFile &) = default;
};
struct ViewPriority {
    ViewerPriority priority = ViewerPriority::Decline;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ViewPriority> fromJson(const QJsonObject &object);
    friend bool operator==(const ViewPriority &, const ViewPriority &) = default;
};
struct ViewProperty {
    std::optional<std::string> group = std::nullopt;
    std::string name;
    std::string value;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ViewProperty> fromJson(const QJsonObject &object);
    friend bool operator==(const ViewProperty &, const ViewProperty &) = default;
};
struct ViewContent {
    std::string kind; // text | html | image | pdf | properties; richText has no wire form
    std::optional<std::string> text = std::nullopt;
    std::optional<QByteArray> data = std::nullopt;
    std::optional<std::vector<ViewProperty>> properties = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ViewContent> fromJson(const QJsonObject &object);
    friend bool operator==(const ViewContent &, const ViewContent &) = default;
};

struct Field {
    std::string id;
    std::string displayName;
    FieldKind kind = FieldKind::Text;
    [[nodiscard]] FieldDescriptor descriptor() const;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Field> fromJson(const QJsonObject &object);
    friend bool operator==(const Field &, const Field &) = default;
};
struct Fields {
    std::vector<Field> fields;
    [[nodiscard]] QJsonObject toJson() const;
    // Unknown descriptors are omitted, without hiding other fields from that plugin.
    [[nodiscard]] static std::optional<Fields> fromJson(const QJsonObject &object);
    friend bool operator==(const Fields &, const Fields &) = default;
};
struct FieldRequest {
    std::string field;
    std::string path;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<FieldRequest> fromJson(const QJsonObject &object);
    friend bool operator==(const FieldRequest &, const FieldRequest &) = default;
};
struct FieldValueDTO {
    FieldValue value;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<FieldValueDTO> fromJson(const QJsonObject &object);
    friend bool operator==(const FieldValueDTO &, const FieldValueDTO &) = default;
};

// Unix seconds ↔ the wire's reference-date seconds.
inline constexpr double kReferenceDateUnixSeconds = 978307200.0;
[[nodiscard]] double wireDate(double unixSeconds);
[[nodiscard]] double unixDate(double wireSeconds);

// The file-system capability bits (`FileSystemPluginCapabilities`), declared
// at handshake and honoured by the UI: an action the plugin cannot do is
// disabled rather than offered and then failed.
namespace fscap {
inline constexpr int write = 1 << 0;
inline constexpr int remove = 1 << 1;
inline constexpr int makeDirectory = 1 << 2;
inline constexpr int rename = 1 << 3;
inline constexpr int resume = 1 << 4;
inline constexpr int session = 1 << 5;
inline constexpr int ownConnectionPerTransfer = 1 << 6;
inline constexpr int backedByLocalFiles = 1 << 7;
} // namespace fscap

// Published WCX/PackerCapabilities bits. `remove` is C++'s spelling of `delete`.
namespace pkcap {
inline constexpr int create = 1 << 0;
inline constexpr int modify = 1 << 1;
inline constexpr int remove = 1 << 2;
inline constexpr int multipleFiles = 1 << 3;
inline constexpr int options = 1 << 4;
inline constexpr int detectByContent = 1 << 5;
inline constexpr int searchable = 1 << 6;
inline constexpr int encrypt = 1 << 7;
inline constexpr int solid = 1 << 8;
inline constexpr int multiVolume = 1 << 9;
} // namespace pkcap

struct ArchiveEntry {
    std::string path;
    bool isDirectory = false;
    std::optional<std::int64_t> size = std::nullopt;
    std::optional<std::int64_t> packedSize = std::nullopt;
    std::optional<double> modifiedUnixSeconds = std::nullopt;
    bool isEncrypted = false;
    std::optional<std::string> method = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ArchiveEntry> fromJson(const QJsonObject &object);
    friend bool operator==(const ArchiveEntry &, const ArchiveEntry &) = default;
};

struct ArchiveEntries {
    std::vector<ArchiveEntry> entries;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ArchiveEntries> fromJson(const QJsonObject &object);
    friend bool operator==(const ArchiveEntries &, const ArchiveEntries &) = default;
};

struct Extract {
    std::string archive;
    std::string entry;
    std::string destination;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Extract> fromJson(const QJsonObject &object);
    friend bool operator==(const Extract &, const Extract &) = default;
};

struct PackInput {
    std::string source;
    std::string pathInArchive;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<PackInput> fromJson(const QJsonObject &object);
    friend bool operator==(const PackInput &, const PackInput &) = default;
};

struct Pack {
    std::string archive;
    std::vector<PackInput> files = {};
    bool savePaths = true;
    std::optional<int> compressionLevel = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Pack> fromJson(const QJsonObject &object);
    friend bool operator==(const Pack &, const Pack &) = default;
};

// The host's payload on the first hello request. Older hosts sent {}, which
// is the one legacy representation: SDK 2...2 with no advertised services.
struct HostHello {
    std::optional<std::string> hostVersion = std::nullopt;
    int minimumSDKVersion = 2;
    int sdkVersion = 2;
    int services = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<HostHello> fromJson(const QJsonObject &object);
    friend bool operator==(const HostHello &, const HostHello &) = default;
};

// Fire-and-forget request payload naming the request the host abandoned.
struct Cancel {
    int id = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Cancel> fromJson(const QJsonObject &object);
    friend bool operator==(const Cancel &, const Cancel &) = default;
};

// Optional payload on a negotiated non-final single-reply keep-alive. Named
// distinctly from the author-facing Progress in host_services.hpp.
struct WireProgress {
    std::optional<std::string> source = std::nullopt;
    std::optional<std::string> destination = std::nullopt;
    std::optional<std::int64_t> bytesTransferred = std::nullopt;
    std::optional<std::int64_t> totalBytes = std::nullopt;
    std::optional<int> percent = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<WireProgress> fromJson(const QJsonObject &object);
    friend bool operator==(const WireProgress &, const WireProgress &) = default;
};

struct Hello {
    std::string id;
    std::string displayName;
    int sdkVersion = 2;
    std::optional<int> fileSystemCapabilities = std::nullopt;
    std::optional<int> packerCapabilities = std::nullopt;
    std::optional<std::vector<std::string>> packerExtensions = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Hello> fromJson(const QJsonObject &object);
    friend bool operator==(const Hello &, const Hello &) = default;
};

struct Path {
    std::string path;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Path> fromJson(const QJsonObject &object);
    friend bool operator==(const Path &, const Path &) = default;
};

struct Entry {
    std::string name;
    bool isDirectory = false;
    std::optional<std::int64_t> size = std::nullopt;
    std::optional<double> modifiedUnixSeconds = std::nullopt;
    std::optional<std::uint16_t> posixPermissions = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Entry> fromJson(const QJsonObject &object);
    friend bool operator==(const Entry &, const Entry &) = default;
};

struct Entries {
    std::vector<Entry> entries;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Entries> fromJson(const QJsonObject &object);
    friend bool operator==(const Entries &, const Entries &) = default;
};

struct Chunk {
    QByteArray data; // empty: end of file
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Chunk> fromJson(const QJsonObject &object);
    friend bool operator==(const Chunk &, const Chunk &) = default;
};

// fs.openRead: `path` from `offset` bytes in (resume).
struct OpenRead {
    std::string path;
    std::uint64_t offset = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<OpenRead> fromJson(const QJsonObject &object);
    friend bool operator==(const OpenRead &, const OpenRead &) = default;
};

// fs.openWrite: bytes for `path`, which must stay INVISIBLE under that name
// until fs.commitWrite and vanish on fs.abortWrite. `resumeAt`: the offset
// already present, for plugins declaring `resume`.
struct OpenWrite {
    std::string path;
    std::optional<std::uint64_t> resumeAt = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<OpenWrite> fromJson(const QJsonObject &object);
    friend bool operator==(const OpenWrite &, const OpenWrite &) = default;
};

// The reply to fs.openRead / fs.openWrite, and the argument of every call on
// that open file. Handles are the plugin's to number.
struct Handle {
    std::int64_t handle = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Handle> fromJson(const QJsonObject &object);
    friend bool operator==(const Handle &, const Handle &) = default;
};

// fs.readChunk: up to `maxBytes` (never above kMaxChunkBytes) of the next
// bytes; an EMPTY Chunk in reply means end of file.
struct ReadChunk {
    std::int64_t handle = 0;
    int maxBytes = 0;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<ReadChunk> fromJson(const QJsonObject &object);
    friend bool operator==(const ReadChunk &, const ReadChunk &) = default;
};

// fs.writeChunk: the next bytes, in order; the host sends the next only
// after the (empty) reply.
struct WriteChunk {
    std::int64_t handle = 0;
    QByteArray data;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<WriteChunk> fromJson(const QJsonObject &object);
    friend bool operator==(const WriteChunk &, const WriteChunk &) = default;
};

struct Delete {
    std::string path;
    bool isDirectory = false;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Delete> fromJson(const QJsonObject &object);
    friend bool operator==(const Delete &, const Delete &) = default;
};

struct Rename {
    std::string path;
    std::string newPath;
    bool copy = false;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<Rename> fromJson(const QJsonObject &object);
    friend bool operator==(const Rename &, const Rename &) = default;
};

// fs.probe's answer: absent | exists | resumable (with the offset already
// there) | unknown (the engine finds out itself).
struct DestinationState {
    std::string state;
    std::optional<std::uint64_t> offset = std::nullopt;
    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::optional<DestinationState> fromJson(const QJsonObject &object);
    friend bool operator==(const DestinationState &, const DestinationState &) = default;
};

// A payload as the bytes the envelope carries.
template <typename T> [[nodiscard]] QByteArray encodePayload(const T &value) {
    return QJsonDocument(value.toJson()).toJson(QJsonDocument::Compact);
}
template <typename T> [[nodiscard]] std::optional<T> decodePayload(const QByteArray &json) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) {
        return std::nullopt;
    }
    return T::fromJson(document.object());
}

} // namespace tc4::pluginsdk
