#include "tc4/pluginsdk/payloads.hpp"
#include "tc4/pluginsdk/wire.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <string>

using namespace tc4::pluginsdk;

// Scenario source: tc4mac FrameWriterTests and TCPluginSDKTests.dtoRoundTrip —
// the wire is the published one, so what these pin is compatibility.

// NOLINTBEGIN(bugprone-unchecked-optional-access): every access follows a
// REQUIRE(has_value()) the check cannot see through (Catch2's decomposer)

TEST_CASE("a frame is a 4-byte big-endian length then the bytes, and reads back",
          "[pluginsdk][wire]") {
    const QByteArray framed = frame("abc");
    REQUIRE(framed.size() == 7);
    CHECK(framed.at(0) == 0);
    CHECK(framed.at(3) == 3);
    CHECK(framed.mid(4) == "abc");
    CHECK(frameLength(framed.left(4)) == 3);
    const QByteArray big = frame(QByteArray(70'000, 'x'));
    CHECK(frameLength(big.left(4)) == 70'000);
}

TEST_CASE("an implausible frame length is refused before anything is allocated",
          "[pluginsdk][wire]") {
    CHECK_THROWS_AS(frameLength(QByteArray("\0\0\0\0", 4)), PluginError);
    CHECK_THROWS_AS(frameLength(QByteArray("\x7f\xff\xff\xff", 4)), PluginError);
    CHECK_THROWS_AS(frameLength(QByteArray("\0\0", 2)), PluginError);
    CHECK_NOTHROW(frameLength(QByteArray("\x04\0\0\0", 4))); // exactly 64 MiB
    CHECK_THROWS_AS(frameLength(QByteArray("\x04\0\0\x01", 4)), PluginError);
}

TEST_CASE("the host's frame refuses a payload past the cap; the author's does not judge",
          "[pluginsdk][wire]") {
    const QByteArray tooBig(static_cast<qsizetype>(kMaxFrameLength) + 1, 'x');
    CHECK_THROWS_AS(checkedFrame(tooBig), PluginError);
    CHECK(frame(tooBig).size() == tooBig.size() + 4);
    try {
        (void)checkedFrame(tooBig);
    } catch (const PluginError &error) {
        CHECK(error.kind() == ErrorKind::Failed);
        CHECK(error.detail().find("too large") != std::string::npos);
    }
}

TEST_CASE("the envelope carries the payload as base64, the way Swift's Data travels",
          "[pluginsdk][wire]") {
    const Request request{.id = 7, .method = "fs.stat", .payload = R"({"path":"/a"})"};
    const QByteArray json = encode(request);
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    CHECK(object.value("id").toInt() == 7);
    CHECK(object.value("method").toString() == "fs.stat");
    CHECK(object.value("payload").toString() == QString::fromLatin1(request.payload.toBase64()));
    const auto back = decodeRequest(json);
    REQUIRE(back.has_value());
    CHECK(*back == request);
    CHECK_FALSE(decodeRequest("{\"method\":\"x\"}").has_value()); // no id
    CHECK_FALSE(decodeRequest("not json").has_value());
}

TEST_CASE("a response round-trips with a payload, with an error, final or not",
          "[pluginsdk][wire]") {
    const Response ok{
        .id = 3, .payload = QByteArray("{}"), .error = std::nullopt, .isFinal = false};
    const auto okBack = decodeResponse(encode(ok));
    REQUIRE(okBack.has_value());
    CHECK(*okBack == ok);

    const Response failed{.id = 4,
                          .payload = std::nullopt,
                          .error = ErrorPayload{.kind = ErrorKind::NotFound, .detail = "/nope"},
                          .isFinal = true};
    const QJsonObject object = QJsonDocument::fromJson(encode(failed)).object();
    CHECK(object.value("error").toObject().value("kind").toString() == "notFound");
    CHECK_FALSE(object.contains("payload"));
    const auto failedBack = decodeResponse(encode(failed));
    REQUIRE(failedBack.has_value());
    CHECK(*failedBack == failed);
    // isFinal defaults to true only when absent; explicit null is not an absent field.
    CHECK(decodeResponse(R"({"id":1})")->isFinal);
    CHECK_FALSE(decodeResponse(R"({"id":1,"isFinal":null})").has_value());
    for (const QByteArray &bad : {QByteArray{R"({"id":1,"isFinal":1})"},
                                  QByteArray{R"({"id":1,"isFinal":"true"})"},
                                  QByteArray{R"({"id":1,"isFinal":{}})"},
                                  QByteArray{R"({"id":1,"isFinal":[]})"}}) {
        CHECK_FALSE(decodeResponse(bad).has_value());
    }
    // An unknown error kind is unreadable.
    CHECK_FALSE(decodeResponse(R"({"id":1,"error":{"kind":"wat","detail":""}})").has_value());
}

TEST_CASE("error kinds spell as the published enum", "[pluginsdk][wire]") {
    CHECK(wireName(ErrorKind::PermissionDenied) == "permissionDenied");
    CHECK(errorKindNamed("alreadyExists") == ErrorKind::AlreadyExists);
    CHECK_FALSE(errorKindNamed("nope").has_value());
    const PluginError error(ErrorKind::Cancelled, "");
    CHECK(error.kind() == ErrorKind::Cancelled);
    CHECK(std::string(error.what()).starts_with("cancelled"));
}

TEST_CASE("payload DTOs round-trip, dates as reference-date seconds, bytes as base64",
          "[pluginsdk][wire]") {
    Entry entry;
    entry.name = "a.jpg";
    entry.size = 1234;
    entry.modifiedUnixSeconds = 1'790'467'200.0; // 2026-09-27T00:00:00Z
    entry.posixPermissions = 0644;
    const QJsonObject json = entry.toJson();
    CHECK(json.value("modified").toDouble() == 812'160'000.0); // seconds since 2001-01-01
    CHECK(json.value("size").toDouble() == 1234.0);
    CHECK(Entry::fromJson(json) == entry);
    Entry lean;
    lean.name = "dir";
    lean.isDirectory = true;
    CHECK_FALSE(lean.toJson().contains("size"));
    CHECK(Entry::fromJson(lean.toJson()) == lean);
    CHECK_FALSE(Entry::fromJson(QJsonObject{{"name", "x"}}).has_value()); // isDirectory required

    const Entries entries{.entries = {entry, lean}};
    CHECK(decodePayload<Entries>(encodePayload(entries)) == entries);

    const Chunk chunk{.data = QByteArray("\x00\x01\xff", 3)};
    CHECK(chunk.toJson().value("data").toString() == "AAH/");
    CHECK(decodePayload<Chunk>(encodePayload(chunk)) == chunk);

    const OpenRead read{.path = "/f", .offset = 4'294'967'296ULL};
    CHECK(decodePayload<OpenRead>(encodePayload(read)) == read);
    const OpenWrite write{.path = "/f", .resumeAt = 12};
    CHECK(decodePayload<OpenWrite>(encodePayload(write)) == write);
    const WriteChunk wc{.handle = 2, .data = "hi"};
    CHECK(decodePayload<WriteChunk>(encodePayload(wc)) == wc);
    const Rename rename{.path = "/a", .newPath = "/b", .copy = true};
    CHECK(decodePayload<Rename>(encodePayload(rename)) == rename);
    const Delete remove{.path = "/a", .isDirectory = false};
    CHECK(decodePayload<Delete>(encodePayload(remove)) == remove);
    const DestinationState resumable{.state = "resumable", .offset = 99};
    CHECK(decodePayload<DestinationState>(encodePayload(resumable)) == resumable);
    CHECK(decodePayload<Handle>(encodePayload(Handle{.handle = 5}))->handle == 5);
    CHECK(
        decodePayload<ReadChunk>(encodePayload(ReadChunk{.handle = 5, .maxBytes = 8}))->maxBytes ==
        8);
}

TEST_CASE("host hello and cancellation match the shared SDK 2 wire", "[pluginsdk][wire]") {
    const HostHello hello{.hostVersion = "1.2.3",
                          .minimumSDKVersion = 2,
                          .sdkVersion = 2,
                          .services = hostsvc::singleReplyKeepAlive | hostsvc::requestCancellation};
    CHECK(decodePayload<HostHello>(encodePayload(hello)) == hello);
    CHECK(decodePayload<HostHello>("{}") == HostHello{});
    CHECK(encodePayload(HostHello{}) == "{}");
    CHECK_FALSE(decodePayload<HostHello>(R"({"hostVersion":"1.2.3"})").has_value());
    CHECK_FALSE(
        decodePayload<HostHello>(R"({"hostVersion":"1.2.3","minimumSDKVersion":2,"sdkVersion":2})")
            .has_value());

    const Cancel cancel{.id = 2};
    CHECK(decodePayload<Cancel>(encodePayload(cancel)) == cancel);
    CHECK(encode(Request{.id = 3, .method = method::cancel, .payload = encodePayload(cancel)}) ==
          R"({"id":3,"method":"cancel","payload":"eyJpZCI6Mn0="})");

    const WireProgress progress{.source = "from",
                                .destination = "to",
                                .bytesTransferred = 7,
                                .totalBytes = 9,
                                .percent = 77};
    CHECK(decodePayload<WireProgress>(encodePayload(progress)) == progress);
    CHECK(decodeResponse(R"({"id":2,"isFinal":false})") ==
          Response{.id = 2, .payload = std::nullopt, .error = std::nullopt, .isFinal = false});
}

TEST_CASE("hello carries the identity, the SDK and the capability bits", "[pluginsdk][wire]") {
    Hello hello;
    hello.id = "com.example.fs";
    hello.displayName = "Example";
    hello.fileSystemCapabilities = fscap::write | fscap::resume;
    hello.packerExtensions = std::vector<std::string>{"mht"};
    const auto back = decodePayload<Hello>(encodePayload(hello));
    REQUIRE(back.has_value());
    CHECK(*back == hello);
    CHECK(back->sdkVersion == kSdkVersion);
    CHECK_FALSE(decodePayload<Hello>(R"({"id":"x"})").has_value());
}

// NOLINTEND(bugprone-unchecked-optional-access)
