#include "tc4/pluginsdk/payloads.hpp"

#include "tc4/pluginsdk/wire.hpp"

#include <QJsonArray>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>

#include <algorithm>

#include "wire_numbers.hpp"

namespace tc4::pluginsdk {
namespace {
using wire_numbers::kLargestCount;
using wire_numbers::kLargestPermissions;
using wire_numbers::kLargestSize;
using wire_numbers::kSmallestHandle;
using wire_numbers::optionalSeconds;
using wire_numbers::optionalWhole;
using wire_numbers::requiredWhole;

QString text(const std::string &value) {
    return QString::fromStdString(value);
}

// Required string / bool fields, or nothing. Numbers: wire_numbers.hpp.
std::optional<std::string> requiredString(const QJsonObject &object, const char *key) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (!value.isString()) {
        return std::nullopt;
    }
    return value.toString().toStdString();
}
bool optionalString(const QJsonObject &object, const char *key, std::optional<std::string> &out) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (wire_numbers::isMissing(value)) {
        return true;
    }
    if (!value.isString()) {
        return false;
    }
    out = value.toString().toStdString();
    return true;
}
std::optional<bool> requiredBool(const QJsonObject &object, const char *key) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (!value.isBool()) {
        return std::nullopt;
    }
    return value.toBool();
}
// A handle is the plugin's to number: any whole Int64.
std::optional<std::int64_t> requiredHandle(const QJsonObject &object) {
    return requiredWhole<std::int64_t>(object, "handle", kSmallestHandle, kLargestSize);
}
// An optional date, turned from the wire's seconds into Unix seconds.
bool optionalDate(const QJsonObject &object, std::optional<double> &out) {
    std::optional<double> wireSeconds;
    if (!optionalSeconds(object, "modified", wireSeconds)) {
        return false;
    }
    if (wireSeconds) {
        out = unixDate(*wireSeconds);
    }
    return true;
}
QByteArray base64Of(const QJsonObject &object, const char *key) {
    return QByteArray::fromBase64(object.value(QLatin1String(key)).toString().toLatin1());
}
// A size or an offset as the wire carries it: a whole number, exact. Through
// a floating-point value it would be rounded past 2^53.
qint64 wholeOf(std::uint64_t value) {
    return static_cast<qint64>(std::min(value, static_cast<std::uint64_t>(kLargestSize)));
}
QString base64(const QByteArray &bytes) {
    return QString::fromLatin1(bytes.toBase64());
}
} // namespace

double wireDate(double unixSeconds) {
    return unixSeconds - kReferenceDateUnixSeconds;
}

double unixDate(double wireSeconds) {
    return wireSeconds + kReferenceDateUnixSeconds;
}

QJsonObject HostHello::toJson() const {
    if (!hostVersion) {
        return {};
    }
    return {{QLatin1String("hostVersion"), text(*hostVersion)},
            {QLatin1String("minimumSDKVersion"), minimumSDKVersion},
            {QLatin1String("sdkVersion"), sdkVersion},
            {QLatin1String("services"), services}};
}

std::optional<HostHello> HostHello::fromJson(const QJsonObject &object) {
    if (object.isEmpty()) {
        return HostHello{};
    }
    auto hostVersion = requiredString(object, "hostVersion");
    const auto minimumSDKVersion =
        requiredWhole<int>(object, "minimumSDKVersion", 0, kLargestCount);
    const auto sdkVersion = requiredWhole<int>(object, "sdkVersion", 0, kLargestCount);
    const auto services = requiredWhole<int>(object, "services", 0, kLargestCount);
    if (!hostVersion || !minimumSDKVersion || !sdkVersion || !services) {
        return std::nullopt;
    }
    return HostHello{.hostVersion = std::move(hostVersion),
                     .minimumSDKVersion = *minimumSDKVersion,
                     .sdkVersion = *sdkVersion,
                     .services = *services};
}

QJsonObject Cancel::toJson() const {
    return {{QLatin1String("id"), id}};
}

std::optional<Cancel> Cancel::fromJson(const QJsonObject &object) {
    const auto id = requiredWhole<int>(object, "id", wire_numbers::kSmallestCount, kLargestCount);
    return id ? std::optional(Cancel{.id = *id}) : std::nullopt;
}

QJsonObject WireProgress::toJson() const {
    QJsonObject object;
    if (source) {
        object.insert(QLatin1String("source"), text(*source));
    }
    if (destination) {
        object.insert(QLatin1String("destination"), text(*destination));
    }
    if (bytesTransferred) {
        object.insert(QLatin1String("bytesTransferred"), static_cast<qint64>(*bytesTransferred));
    }
    if (totalBytes) {
        object.insert(QLatin1String("totalBytes"), static_cast<qint64>(*totalBytes));
    }
    if (percent) {
        object.insert(QLatin1String("percent"), *percent);
    }
    return object;
}

std::optional<WireProgress> WireProgress::fromJson(const QJsonObject &object) {
    WireProgress progress;
    if (!optionalString(object, "source", progress.source) ||
        !optionalString(object, "destination", progress.destination) ||
        !optionalWhole(object,
                       "bytesTransferred",
                       wire_numbers::kSmallestHandle,
                       kLargestSize,
                       progress.bytesTransferred) ||
        !optionalWhole(object,
                       "totalBytes",
                       wire_numbers::kSmallestHandle,
                       kLargestSize,
                       progress.totalBytes) ||
        !optionalWhole(
            object, "percent", wire_numbers::kSmallestCount, kLargestCount, progress.percent)) {
        return std::nullopt;
    }
    return progress;
}

QJsonObject Hello::toJson() const {
    QJsonObject object;
    object.insert(QLatin1String("id"), text(id));
    object.insert(QLatin1String("displayName"), text(displayName));
    object.insert(QLatin1String("sdkVersion"), sdkVersion);
    if (fileSystemCapabilities) {
        object.insert(QLatin1String("fileSystemCapabilities"), *fileSystemCapabilities);
    }
    if (packerCapabilities) {
        object.insert(QLatin1String("packerCapabilities"), *packerCapabilities);
    }
    if (packerExtensions) {
        QJsonArray extensions;
        for (const auto &extension : *packerExtensions) {
            extensions.append(text(extension));
        }
        object.insert(QLatin1String("packerExtensions"), extensions);
    }
    return object;
}

std::optional<Hello> Hello::fromJson(const QJsonObject &object) {
    const auto id = requiredString(object, "id");
    const auto displayName = requiredString(object, "displayName");
    const auto sdkVersion = requiredWhole<int>(object, "sdkVersion", 0, kLargestCount);
    if (!id || !displayName || !sdkVersion) {
        return std::nullopt;
    }
    Hello hello;
    hello.id = *id;
    hello.displayName = *displayName;
    hello.sdkVersion = *sdkVersion;
    if (!optionalWhole(
            object, "fileSystemCapabilities", 0, kLargestCount, hello.fileSystemCapabilities) ||
        !optionalWhole(object, "packerCapabilities", 0, kLargestCount, hello.packerCapabilities)) {
        return std::nullopt;
    }
    if (const QJsonValue extensions = object.value(QLatin1String("packerExtensions"));
        extensions.isArray()) {
        std::vector<std::string> list;
        for (const auto &extension : extensions.toArray()) {
            list.push_back(extension.toString().toStdString());
        }
        hello.packerExtensions = std::move(list);
    }
    return hello;
}

QJsonObject Path::toJson() const {
    return {{QLatin1String("path"), text(path)}};
}

std::optional<Path> Path::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    if (!path) {
        return std::nullopt;
    }
    return Path{.path = *path};
}

QJsonObject Entry::toJson() const {
    QJsonObject object;
    object.insert(QLatin1String("name"), text(name));
    object.insert(QLatin1String("isDirectory"), isDirectory);
    if (size) {
        object.insert(QLatin1String("size"), static_cast<qint64>(*size));
    }
    if (modifiedUnixSeconds) {
        object.insert(QLatin1String("modified"), wireDate(*modifiedUnixSeconds));
    }
    if (posixPermissions) {
        object.insert(QLatin1String("posixPermissions"), static_cast<int>(*posixPermissions));
    }
    return object;
}

std::optional<Entry> Entry::fromJson(const QJsonObject &object) {
    const auto name = requiredString(object, "name");
    const auto isDirectory = requiredBool(object, "isDirectory");
    if (!name || !isDirectory) {
        return std::nullopt;
    }
    Entry entry;
    entry.name = *name;
    entry.isDirectory = *isDirectory;
    if (!optionalWhole(object, "size", 0, kLargestSize, entry.size) ||
        !optionalDate(object, entry.modifiedUnixSeconds) ||
        !optionalWhole(
            object, "posixPermissions", 0, kLargestPermissions, entry.posixPermissions)) {
        return std::nullopt;
    }
    return entry;
}

QJsonObject Entries::toJson() const {
    QJsonArray list;
    for (const auto &entry : entries) {
        list.append(entry.toJson());
    }
    return {{QLatin1String("entries"), list}};
}

std::optional<Entries> Entries::fromJson(const QJsonObject &object) {
    const QJsonValue list = object.value(QLatin1String("entries"));
    if (!list.isArray()) {
        return std::nullopt;
    }
    Entries entries;
    for (const auto &item : list.toArray()) {
        const auto entry = Entry::fromJson(item.toObject());
        if (!entry) {
            return std::nullopt;
        }
        entries.entries.push_back(*entry);
    }
    return entries;
}

QJsonObject Chunk::toJson() const {
    return {{QLatin1String("data"), base64(data)}};
}

std::optional<Chunk> Chunk::fromJson(const QJsonObject &object) {
    if (!object.value(QLatin1String("data")).isString()) {
        return std::nullopt;
    }
    return Chunk{.data = base64Of(object, "data")};
}

QJsonObject OpenRead::toJson() const {
    return {{QLatin1String("path"), text(path)}, {QLatin1String("offset"), wholeOf(offset)}};
}

std::optional<OpenRead> OpenRead::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    std::optional<std::uint64_t> offset;
    if (!path || !optionalWhole(object, "offset", 0, kLargestSize, offset)) {
        return std::nullopt;
    }
    return OpenRead{.path = *path, .offset = offset.value_or(0)};
}

QJsonObject OpenWrite::toJson() const {
    QJsonObject object{{QLatin1String("path"), text(path)}};
    if (resumeAt) {
        object.insert(QLatin1String("resumeAt"), wholeOf(*resumeAt));
    }
    return object;
}

std::optional<OpenWrite> OpenWrite::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    std::optional<std::uint64_t> resumeAt;
    if (!path || !optionalWhole(object, "resumeAt", 0, kLargestSize, resumeAt)) {
        return std::nullopt;
    }
    return OpenWrite{.path = *path, .resumeAt = resumeAt};
}

QJsonObject Handle::toJson() const {
    return {{QLatin1String("handle"), static_cast<qint64>(handle)}};
}

std::optional<Handle> Handle::fromJson(const QJsonObject &object) {
    const auto handle = requiredHandle(object);
    if (!handle) {
        return std::nullopt;
    }
    return Handle{.handle = *handle};
}

QJsonObject ReadChunk::toJson() const {
    return {{QLatin1String("handle"), static_cast<qint64>(handle)},
            {QLatin1String("maxBytes"), maxBytes}};
}

std::optional<ReadChunk> ReadChunk::fromJson(const QJsonObject &object) {
    const auto handle = requiredHandle(object);
    const auto maxBytes =
        requiredWhole<int>(object, "maxBytes", 0, static_cast<std::int64_t>(kMaxChunkBytes));
    if (!handle || !maxBytes) {
        return std::nullopt;
    }
    return ReadChunk{.handle = *handle, .maxBytes = *maxBytes};
}

QJsonObject WriteChunk::toJson() const {
    return {{QLatin1String("handle"), static_cast<qint64>(handle)},
            {QLatin1String("data"), base64(data)}};
}

std::optional<WriteChunk> WriteChunk::fromJson(const QJsonObject &object) {
    const auto handle = requiredHandle(object);
    if (!handle || !object.value(QLatin1String("data")).isString()) {
        return std::nullopt;
    }
    return WriteChunk{.handle = *handle, .data = base64Of(object, "data")};
}

QJsonObject Delete::toJson() const {
    return {{QLatin1String("path"), text(path)}, {QLatin1String("isDirectory"), isDirectory}};
}

std::optional<Delete> Delete::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    const auto isDirectory = requiredBool(object, "isDirectory");
    if (!path || !isDirectory) {
        return std::nullopt;
    }
    return Delete{.path = *path, .isDirectory = *isDirectory};
}

QJsonObject Rename::toJson() const {
    return {{QLatin1String("path"), text(path)},
            {QLatin1String("newPath"), text(newPath)},
            {QLatin1String("copy"), copy}};
}

std::optional<Rename> Rename::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    const auto newPath = requiredString(object, "newPath");
    const auto copy = requiredBool(object, "copy");
    if (!path || !newPath || !copy) {
        return std::nullopt;
    }
    return Rename{.path = *path, .newPath = *newPath, .copy = *copy};
}

QJsonObject DestinationState::toJson() const {
    QJsonObject object{{QLatin1String("state"), text(state)}};
    if (offset) {
        object.insert(QLatin1String("offset"), wholeOf(*offset));
    }
    return object;
}

std::optional<DestinationState> DestinationState::fromJson(const QJsonObject &object) {
    const auto state = requiredString(object, "state");
    std::optional<std::uint64_t> offset;
    if (!state || !optionalWhole(object, "offset", 0, kLargestSize, offset)) {
        return std::nullopt;
    }
    return DestinationState{.state = *state, .offset = offset};
}

QJsonObject ArchiveEntry::toJson() const {
    QJsonObject object{{QLatin1String("path"), text(path)},
                       {QLatin1String("isDirectory"), isDirectory},
                       {QLatin1String("isEncrypted"), isEncrypted}};
    if (size) {
        object.insert(QLatin1String("size"), static_cast<qint64>(*size));
    }
    if (packedSize) {
        object.insert(QLatin1String("packedSize"), static_cast<qint64>(*packedSize));
    }
    if (modifiedUnixSeconds) {
        object.insert(QLatin1String("modified"), wireDate(*modifiedUnixSeconds));
    }
    if (method) {
        object.insert(QLatin1String("method"), text(*method));
    }
    return object;
}

namespace {
template <typename T>
std::optional<std::vector<T>> arrayOf(const QJsonObject &object, const char *key) {
    const auto value = object.value(QLatin1String(key));
    if (!value.isArray()) {
        return std::nullopt;
    }
    std::vector<T> result;
    for (const auto &item : value.toArray()) {
        const auto decoded = T::fromJson(item.toObject());
        if (!item.isObject() || !decoded) {
            return std::nullopt;
        }
        result.push_back(*decoded);
    }
    return result;
}
} // namespace

std::optional<ArchiveEntry> ArchiveEntry::fromJson(const QJsonObject &object) {
    const auto path = requiredString(object, "path");
    const auto directory = requiredBool(object, "isDirectory");
    if (!path || !directory) {
        return std::nullopt;
    }
    ArchiveEntry entry{.path = *path, .isDirectory = *directory};
    if (!optionalWhole(object, "size", 0, kLargestSize, entry.size) ||
        !optionalWhole(object, "packedSize", 0, kLargestSize, entry.packedSize) ||
        !optionalDate(object, entry.modifiedUnixSeconds)) {
        return std::nullopt;
    }
    const auto encrypted = object.value(QLatin1String("isEncrypted"));
    if (!encrypted.isUndefined() && !encrypted.isBool()) {
        return std::nullopt;
    }
    entry.isEncrypted = encrypted.toBool(false);
    entry.method = requiredString(object, "method");
    return entry;
}

QJsonObject ArchiveEntries::toJson() const {
    QJsonArray array;
    for (const auto &entry : entries) {
        array.append(entry.toJson());
    }
    return {{QLatin1String("entries"), array}};
}

std::optional<ArchiveEntries> ArchiveEntries::fromJson(const QJsonObject &object) {
    const auto entries = arrayOf<ArchiveEntry>(object, "entries");
    if (!entries) {
        return std::nullopt;
    }
    return ArchiveEntries{.entries = *entries};
}

QJsonObject Extract::toJson() const {
    return {{QLatin1String("archive"), text(archive)},
            {QLatin1String("entry"), text(entry)},
            {QLatin1String("destination"), text(destination)}};
}

std::optional<Extract> Extract::fromJson(const QJsonObject &object) {
    const auto archive = requiredString(object, "archive");
    const auto entry = requiredString(object, "entry");
    const auto destination = requiredString(object, "destination");
    if (!archive || !entry || !destination) {
        return std::nullopt;
    }
    return Extract{.archive = *archive, .entry = *entry, .destination = *destination};
}

QJsonObject PackInput::toJson() const {
    return {{QLatin1String("source"), text(source)},
            {QLatin1String("pathInArchive"), text(pathInArchive)}};
}

std::optional<PackInput> PackInput::fromJson(const QJsonObject &object) {
    const auto source = requiredString(object, "source");
    const auto path = requiredString(object, "pathInArchive");
    if (!source || !path) {
        return std::nullopt;
    }
    return PackInput{.source = *source, .pathInArchive = *path};
}

QJsonObject Pack::toJson() const {
    QJsonArray array;
    for (const auto &file : files) {
        array.append(file.toJson());
    }
    QJsonObject object{{QLatin1String("archive"), text(archive)},
                       {QLatin1String("files"), array},
                       {QLatin1String("savePaths"), savePaths}};
    if (compressionLevel) {
        object.insert(QLatin1String("compressionLevel"), *compressionLevel);
    }
    return object;
}

std::optional<Pack> Pack::fromJson(const QJsonObject &object) {
    const auto archive = requiredString(object, "archive");
    const auto files = arrayOf<PackInput>(object, "files");
    const auto savePaths = requiredBool(object, "savePaths");
    if (!archive || !files || !savePaths) {
        return std::nullopt;
    }
    Pack pack{.archive = *archive, .files = *files, .savePaths = *savePaths};
    const auto level = object.value(QLatin1String("compressionLevel"));
    if (!level.isUndefined() && !level.isNull()) {
        constexpr int kMaxCompressionLevel = 9;
        const int number = level.toInt(-1);
        if (!level.isDouble() || number < 0 || number > kMaxCompressionLevel) {
            return std::nullopt;
        }
        pack.compressionLevel = number;
    }
    return pack;
}

} // namespace tc4::pluginsdk
