#pragma once

#include <QByteArray>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// The host↔plugin wire (Plugin System §2, L-ADR-10): byte for byte the
// published tc4mac plugin SDK, version 2. A plugin is a separate process;
// requests and responses are length-prefixed JSON frames over its standard
// input and output. Each method's payload is its own JSON document carried
// inside the envelope, so adding a method or a field never changes this.
namespace tc4::pluginsdk {

// Frames bigger than this are refused: a corrupt or hostile length must not
// make the host allocate arbitrarily.
inline constexpr std::size_t kMaxFrameLength = std::size_t{64} << 20U;
// The most a read or write chunk carries (base64 inside JSON makes a frame
// ~4/3 of this plus the envelope — far under the frame cap).
inline constexpr std::size_t kMaxChunkBytes = std::size_t{8} << 20U;
inline constexpr std::size_t kFrameHeaderBytes = 4;
// Bumped when the envelope or a payload changes incompatibly; the host
// refuses a plugin built against a newer one rather than guessing. SDK 2
// replaced push-style whole-file reads with pulled chunks; nothing shipped
// on SDK 1, so nothing older is spoken.
inline constexpr int kSdkVersion = 2;
inline constexpr int kMinimumSdkVersion = 2;

// Which failure a plugin reports (`PluginError` on the mac).
enum class ErrorKind : std::uint8_t {
    NotFound,
    AlreadyExists,
    PermissionDenied,
    Cancelled,
    NotSupported,
    Failed
};
[[nodiscard]] std::string_view wireName(ErrorKind kind);
[[nodiscard]] std::optional<ErrorKind> errorKindNamed(std::string_view wireName);

struct ErrorPayload {
    ErrorKind kind = ErrorKind::Failed;
    std::string detail;
    friend bool operator==(const ErrorPayload &, const ErrorPayload &) = default;
};

// A plugin's failure, as the host raises it after an error reply.
class PluginError : public std::runtime_error {
  public:
    PluginError(ErrorKind kind, std::string detail);
    [[nodiscard]] ErrorKind kind() const noexcept { return kind_; }
    [[nodiscard]] const std::string &detail() const noexcept { return detail_; }

  private:
    ErrorKind kind_;
    std::string detail_;
};

struct Request {
    int id = 0;
    std::string method;
    QByteArray payload; // the method's JSON document; empty when it takes none
    friend bool operator==(const Request &, const Request &) = default;
};

struct Response {
    int id = 0;
    std::optional<QByteArray> payload;
    std::optional<ErrorPayload> error;
    // False for an intermediate streamed chunk or a negotiated keep-alive on
    // a long single-reply request. Absent on decode defaults to true; JSON
    // null is invalid.
    bool isFinal = true;
    friend bool operator==(const Response &, const Response &) = default;
};

// The methods a plugin may implement. A plugin answers NotSupported for
// anything outside what its manifest declares.
namespace method {
inline constexpr const char *hello = "hello";
inline constexpr const char *cancel = "cancel";
inline constexpr const char *list = "fs.list";
inline constexpr const char *stat = "fs.stat";
inline constexpr const char *openRead = "fs.openRead";
inline constexpr const char *readChunk = "fs.readChunk";
inline constexpr const char *closeRead = "fs.closeRead";
inline constexpr const char *openWrite = "fs.openWrite";
inline constexpr const char *writeChunk = "fs.writeChunk";
inline constexpr const char *commitWrite = "fs.commitWrite";
inline constexpr const char *abortWrite = "fs.abortWrite";
inline constexpr const char *makeDirectory = "fs.mkdir";
inline constexpr const char *remove = "fs.delete";
inline constexpr const char *rename = "fs.rename";
inline constexpr const char *probe = "fs.probe";
inline constexpr const char *execute = "fs.execute";
inline constexpr const char *archiveEntries = "archive.entries";
inline constexpr const char *archiveExtract = "archive.extract";
inline constexpr const char *archivePack = "archive.pack";
inline constexpr const char *viewerPriority = "viewer.priority";
inline constexpr const char *viewerRender = "viewer.render";
inline constexpr const char *contentFields = "content.fields";
inline constexpr const char *contentValue = "content.value";
} // namespace method

// Host capabilities advertised in HostHello.services. The Linux SDK already
// has an author-facing HostServices class; keep the frozen wire bits in the
// same namespace style as fscap/pkcap without colliding with it.
namespace hostsvc {
inline constexpr int singleReplyKeepAlive = 1 << 0;
inline constexpr int requestCancellation = 1 << 1;
} // namespace hostsvc

// --- Framing: a 4-byte big-endian length, then the JSON ----------------------

[[nodiscard]] QByteArray frame(const QByteArray &payload);
// The host's `frame`: refuses a payload the receiver would reject anyway.
// Throws PluginError(Failed).
[[nodiscard]] QByteArray checkedFrame(const QByteArray &payload);
// The length a 4-byte header announces, refusing an implausible one.
// Throws PluginError(Failed).
[[nodiscard]] std::size_t frameLength(const QByteArray &header);

// --- The envelope on the wire --------------------------------------------------
// `payload` travels as Swift's `Data` does under a plain JSONEncoder: a
// base64 string. That is the published wire, so it is this one.
[[nodiscard]] QByteArray encode(const Request &request);
[[nodiscard]] QByteArray encode(const Response &response);
[[nodiscard]] std::optional<Request> decodeRequest(const QByteArray &json);
[[nodiscard]] std::optional<Response> decodeResponse(const QByteArray &json);

} // namespace tc4::pluginsdk
