#include "tc4/pluginsdk/payloads.hpp"
#include "tc4/pluginsdk/wire.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

// #314 (audit C-F12 and its review addition): every number a peer sends is
// checked for kind and range before use. The published wire types its
// numbers (Int, Int64, UInt64, UInt16, Date); a value outside its type is a
// refused payload, never a converted one.

namespace {
using namespace tc4::pluginsdk;

constexpr double kPastInt32 = 2147483648.0;          // 2^31
constexpr double kPastInt64 = 9223372036854775808.0; // 2^63
constexpr double kPastUInt16 = 65536.0;
constexpr qint64 kLargestChunk = qint64{8} << 20;
constexpr double kPastChunk = static_cast<double>(kLargestChunk + 1);
constexpr double kAbsurd = 1e30;
constexpr double kFraction = 1.5;
constexpr qint64 kLargestInt64 = std::numeric_limits<qint64>::max();

// One number field of one payload: a document that decodes, the field, and
// the values that must make the decode fail.
struct NumberField {
    std::string name;
    QJsonObject valid;
    QString field;
    std::vector<QJsonValue> refused;
    std::function<bool(const QJsonObject &)> decodes;
};

template <typename T> std::function<bool(const QJsonObject &)> decoderOf() {
    return [](const QJsonObject &object) { return T::fromJson(object).has_value(); };
}

std::vector<QJsonValue> notA(std::vector<QJsonValue> numbers) {
    numbers.emplace_back(QStringLiteral("7"));
    numbers.emplace_back(true);
    numbers.emplace_back(QJsonObject{});
    numbers.emplace_back(QJsonArray{});
    return numbers;
}

// A size or an offset: whole, never negative, within Int64.
std::vector<QJsonValue> badSize() {
    return notA({-1, kFraction, kPastInt64, kAbsurd});
}
// A count or a bit set: whole, never negative, within 32 bits.
std::vector<QJsonValue> badCount() {
    return notA({-1, kFraction, kPastInt32, kAbsurd});
}
std::vector<QJsonValue> badSignedInt() {
    return notA({kFraction, kPastInt32, -2147483649.0, kAbsurd});
}
// A handle is the plugin's to number: any whole Int64.
std::vector<QJsonValue> badHandle() {
    return notA({kFraction, kPastInt64, kAbsurd});
}

std::vector<NumberField> numberFields() {
    const QJsonObject hello{{"id", "p"}, {"displayName", "P"}, {"sdkVersion", 2}};
    const QJsonObject entry{{"name", "a"}, {"isDirectory", false}};
    const QJsonObject archiveEntry{{"path", "a"}, {"isDirectory", false}, {"isEncrypted", false}};
    const QJsonObject hostHello{
        {"hostVersion", "1.2.3"}, {"minimumSDKVersion", 2}, {"sdkVersion", 2}, {"services", 3}};
    return {
        {"Hello.sdkVersion", hello, "sdkVersion", badCount(), decoderOf<Hello>()},
        {"Hello.fileSystemCapabilities",
         hello,
         "fileSystemCapabilities",
         badCount(),
         decoderOf<Hello>()},
        {"Hello.packerCapabilities", hello, "packerCapabilities", badCount(), decoderOf<Hello>()},
        {"HostHello.minimumSDKVersion",
         hostHello,
         "minimumSDKVersion",
         badCount(),
         decoderOf<HostHello>()},
        {"HostHello.sdkVersion", hostHello, "sdkVersion", badCount(), decoderOf<HostHello>()},
        {"HostHello.services", hostHello, "services", badCount(), decoderOf<HostHello>()},
        {"Cancel.id", {{"id", 1}}, "id", badSignedInt(), decoderOf<Cancel>()},
        {"WireProgress.bytesTransferred",
         {},
         "bytesTransferred",
         badHandle(),
         decoderOf<WireProgress>()},
        {"WireProgress.totalBytes", {}, "totalBytes", badHandle(), decoderOf<WireProgress>()},
        {"WireProgress.percent", {}, "percent", badSignedInt(), decoderOf<WireProgress>()},
        {"Entry.size", entry, "size", badSize(), decoderOf<Entry>()},
        {"Entry.modified", entry, "modified", notA({}), decoderOf<Entry>()},
        {"Entry.posixPermissions",
         entry,
         "posixPermissions",
         notA({-1, kFraction, kPastUInt16, kAbsurd}),
         decoderOf<Entry>()},
        {"OpenRead.offset", {{"path", "/a"}}, "offset", badSize(), decoderOf<OpenRead>()},
        {"OpenWrite.resumeAt", {{"path", "/a"}}, "resumeAt", badSize(), decoderOf<OpenWrite>()},
        {"DestinationState.offset",
         {{"state", "resumable"}},
         "offset",
         badSize(),
         decoderOf<DestinationState>()},
        {"Handle.handle", {}, "handle", badHandle(), decoderOf<Handle>()},
        {"ReadChunk.handle", {{"maxBytes", 1}}, "handle", badHandle(), decoderOf<ReadChunk>()},
        {"ReadChunk.maxBytes",
         {{"handle", 1}},
         "maxBytes",
         notA({-1, kFraction, kPastChunk, kAbsurd}),
         decoderOf<ReadChunk>()},
        {"WriteChunk.handle", {{"data", ""}}, "handle", badHandle(), decoderOf<WriteChunk>()},
        {"ArchiveEntry.size", archiveEntry, "size", badSize(), decoderOf<ArchiveEntry>()},
        {"ArchiveEntry.packedSize",
         archiveEntry,
         "packedSize",
         badSize(),
         decoderOf<ArchiveEntry>()},
        {"ArchiveEntry.modified", archiveEntry, "modified", notA({}), decoderOf<ArchiveEntry>()},
    };
}

std::string spelled(const QJsonValue &value) {
    return QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).toStdString();
}

QByteArray envelope(const QJsonValue &id) {
    return QJsonDocument(QJsonObject{{"id", id}, {"method", "fs.stat"}, {"isFinal", true}})
        .toJson(QJsonDocument::Compact);
}
} // namespace

TEST_CASE("a number field outside its wire type refuses the whole payload",
          "[pluginsdk][wire][numbers]") {
    for (const auto &field : numberFields()) {
        for (const auto &bad : field.refused) {
            QJsonObject document = field.valid;
            document.insert(field.field, bad);
            INFO(field.name << " = " << spelled(bad));
            CHECK_FALSE(field.decodes(document));
        }
    }
}

TEST_CASE("the ends of each number's range are still read", "[pluginsdk][wire][numbers]") {
    const auto entry = Entry::fromJson({{"name", "a"},
                                        {"isDirectory", false},
                                        {"size", kLargestInt64},
                                        {"posixPermissions", 65535}});
    REQUIRE(entry.has_value());
    CHECK(entry.value_or(Entry{}).size == kLargestInt64);
    CHECK(entry.value_or(Entry{}).posixPermissions == 65535);
    CHECK(Entry::fromJson({{"name", "a"}, {"isDirectory", false}, {"size", 0}})
              .value_or(Entry{})
              .size == 0);

    const auto probe = DestinationState::fromJson({{"state", "resumable"}, {"offset", 0}});
    REQUIRE(probe.has_value());
    CHECK(probe.value_or(DestinationState{}).offset == 0U);
    const auto far =
        OpenRead::fromJson({{"path", "/a"}, {"offset", kLargestInt64}}).value_or(OpenRead{});
    CHECK(far.offset == static_cast<std::uint64_t>(kLargestInt64));

    // A whole number written with a fraction part of zero is a whole number.
    CHECK(Handle::fromJson({{"handle", 7.0}}).value_or(Handle{}).handle == 7);
    // Handles are the plugin's to number: a negative or a wide one is its right.
    CHECK(Handle::fromJson({{"handle", -3}}).has_value());
    CHECK(Handle::fromJson({{"handle", kLargestInt64}}).has_value());
}

TEST_CASE("sizes and offsets cross exactly, past what a floating-point number holds",
          "[pluginsdk][wire][numbers]") {
    constexpr std::int64_t kPastExactDouble = (std::int64_t{1} << 53) + 1;
    for (const std::int64_t value : {kPastExactDouble, std::int64_t{kLargestInt64}}) {
        const auto offset = static_cast<std::uint64_t>(value);
        INFO(value);
        Entry entry;
        entry.name = "a";
        entry.size = value;
        CHECK(Entry::fromJson(entry.toJson()) == entry);
        const OpenRead read{.path = "/a", .offset = offset};
        CHECK(OpenRead::fromJson(read.toJson()) == read);
        const OpenWrite write{.path = "/a", .resumeAt = offset};
        CHECK(OpenWrite::fromJson(write.toJson()) == write);
        const DestinationState state{.state = "resumable", .offset = offset};
        CHECK(DestinationState::fromJson(state.toJson()) == state);
    }
    // The most a read asks for is a chunk.
    CHECK(ReadChunk::fromJson({{"handle", 1}, {"maxBytes", kLargestChunk}}).has_value());
}

TEST_CASE("an optional number may be absent or null, and nothing else but a number",
          "[pluginsdk][wire][numbers]") {
    const QJsonObject entry{{"name", "a"}, {"isDirectory", false}};
    for (const char *field : {"size", "modified", "posixPermissions"}) {
        QJsonObject withNull = entry;
        withNull.insert(QLatin1String(field), QJsonValue(QJsonValue::Null));
        INFO(field);
        CHECK(Entry::fromJson(withNull) == Entry::fromJson(entry));
        CHECK(Entry::fromJson(withNull).has_value());
    }
    const QJsonObject probe{{"state", "absent"}, {"offset", QJsonValue(QJsonValue::Null)}};
    REQUIRE(DestinationState::fromJson(probe).has_value());
    CHECK_FALSE(DestinationState::fromJson(probe).value_or(DestinationState{}).offset.has_value());
    // A required number is not optional.
    CHECK_FALSE(Handle::fromJson({{"handle", QJsonValue(QJsonValue::Null)}}).has_value());
    CHECK_FALSE(Handle::fromJson({}).has_value());
}

TEST_CASE("an envelope whose id is not a whole number in range is refused",
          "[pluginsdk][wire][numbers]") {
    for (const auto &bad : notA({kFraction, kPastInt32, kAbsurd})) {
        INFO("id = " << spelled(bad));
        CHECK_FALSE(decodeRequest(envelope(bad)).has_value());
        CHECK_FALSE(decodeResponse(envelope(bad)).has_value());
    }
    CHECK(decodeResponse(envelope(41)).value_or(Response{}).id == 41);
    CHECK(decodeRequest(envelope(41.0)).value_or(Request{}).id == 41);
}
