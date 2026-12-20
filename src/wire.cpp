#include "tc4/pluginsdk/wire.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>
#include <QtEndian>

#include <array>
#include <utility>

#include "wire_numbers.hpp"

namespace tc4::pluginsdk {
namespace {
constexpr std::array<std::pair<ErrorKind, std::string_view>, 6> kErrorNames{{
    {ErrorKind::NotFound, "notFound"},
    {ErrorKind::AlreadyExists, "alreadyExists"},
    {ErrorKind::PermissionDenied, "permissionDenied"},
    {ErrorKind::Cancelled, "cancelled"},
    {ErrorKind::NotSupported, "notSupported"},
    {ErrorKind::Failed, "failed"},
}};

QString fromView(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

// The envelope's id: a whole number an `int` holds, which is every id a host
// here gives out. Anything else is a frame nobody asked for.
std::optional<int> requestId(const QJsonObject &object) {
    return wire_numbers::requiredWhole<int>(
        object, "id", wire_numbers::kSmallestCount, wire_numbers::kLargestCount);
}
} // namespace

std::string_view wireName(ErrorKind kind) {
    for (const auto &[value, name] : kErrorNames) {
        if (value == kind) {
            return name;
        }
    }
    return "failed";
}

std::optional<ErrorKind> errorKindNamed(std::string_view wireName) {
    for (const auto &[value, name] : kErrorNames) {
        if (name == wireName) {
            return value;
        }
    }
    return std::nullopt;
}

PluginError::PluginError(ErrorKind kind, std::string detail)
    : std::runtime_error(std::string(wireName(kind)) + ": " + detail), kind_(kind),
      detail_(std::move(detail)) {}

QByteArray frame(const QByteArray &payload) {
    QByteArray framed(static_cast<qsizetype>(kFrameHeaderBytes), Qt::Uninitialized);
    qToBigEndian<quint32>(static_cast<quint32>(payload.size()), framed.data());
    framed.append(payload);
    return framed;
}

QByteArray checkedFrame(const QByteArray &payload) {
    if (std::cmp_greater(payload.size(), kMaxFrameLength)) {
        throw PluginError(ErrorKind::Failed,
                          "message too large for the plugin wire: " + // l10n:exempt: diagnostic
                              std::to_string(payload.size()) + " bytes, max " +
                              std::to_string(kMaxFrameLength));
    }
    return frame(payload);
}

std::size_t frameLength(const QByteArray &header) {
    if (std::cmp_not_equal(header.size(), kFrameHeaderBytes)) {
        throw PluginError(ErrorKind::Failed, "short frame header"); // l10n:exempt: diagnostic
    }
    const std::size_t length = qFromBigEndian<quint32>(header.constData());
    if (length == 0 || length > kMaxFrameLength) {
        throw PluginError(ErrorKind::Failed,
                          "frame length out of range: " + // l10n:exempt: diagnostic
                              std::to_string(length));
    }
    return length;
}

QByteArray encode(const Request &request) {
    QJsonObject object;
    object.insert(QLatin1String("id"), request.id);
    object.insert(QLatin1String("method"), QString::fromStdString(request.method));
    object.insert(QLatin1String("payload"), QString::fromLatin1(request.payload.toBase64()));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray encode(const Response &response) {
    QJsonObject object;
    object.insert(QLatin1String("id"), response.id);
    if (response.payload) {
        object.insert(QLatin1String("payload"), QString::fromLatin1(response.payload->toBase64()));
    }
    if (response.error) {
        QJsonObject error;
        error.insert(QLatin1String("kind"), fromView(wireName(response.error->kind)));
        error.insert(QLatin1String("detail"), QString::fromStdString(response.error->detail));
        object.insert(QLatin1String("error"), error);
    }
    object.insert(QLatin1String("isFinal"), response.isFinal);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::optional<Request> decodeRequest(const QByteArray &json) {
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    const auto id = requestId(object);
    const QJsonValue method = object.value(QLatin1String("method"));
    if (!id || !method.isString()) {
        return std::nullopt;
    }
    Request request;
    request.id = *id;
    request.method = method.toString().toStdString();
    request.payload =
        QByteArray::fromBase64(object.value(QLatin1String("payload")).toString().toLatin1());
    return request;
}

std::optional<Response> decodeResponse(const QByteArray &json) {
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    const auto id = requestId(object);
    if (!id) {
        return std::nullopt;
    }
    Response response;
    response.id = *id;
    if (const QJsonValue payload = object.value(QLatin1String("payload")); payload.isString()) {
        response.payload = QByteArray::fromBase64(payload.toString().toLatin1());
    }
    if (const QJsonValue error = object.value(QLatin1String("error")); error.isObject()) {
        const QJsonObject fields = error.toObject();
        const auto kind =
            errorKindNamed(fields.value(QLatin1String("kind")).toString().toStdString());
        if (!kind) {
            return std::nullopt;
        }
        response.error =
            ErrorPayload{.kind = *kind,
                         .detail = fields.value(QLatin1String("detail")).toString().toStdString()};
    }
    const QJsonValue isFinal = object.value(QLatin1String("isFinal"));
    if (isFinal.isUndefined()) {
        response.isFinal = true;
    } else if (isFinal.isBool()) {
        response.isFinal = isFinal.toBool();
    } else {
        return std::nullopt;
    }
    return response;
}

} // namespace tc4::pluginsdk
