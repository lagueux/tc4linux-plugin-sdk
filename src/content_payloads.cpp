#include "tc4/pluginsdk/payloads.hpp"

#include <QJsonArray>

#include <cmath>
#include <limits>
#include <type_traits>

namespace tc4::pluginsdk {
namespace {
std::optional<FieldValue> decodeValue(const QJsonObject &object, FieldKind kind) {
    const auto member = object.value(QString::fromUtf8(kindName(kind)));
    switch (kind) {
    case FieldKind::Text:
        if (member.isString()) {
            return Text{.value = member.toString().toStdString()};
        }
        break;
    case FieldKind::Number:
        // Different sentinels distinguish invalid input from either valid Int64 endpoint.
        if (member.isDouble() && member.toInteger(std::numeric_limits<qint64>::min()) ==
                                     member.toInteger(std::numeric_limits<qint64>::max())) {
            return Number{.value = member.toInteger()};
        }
        break;
    case FieldKind::Decimal: {
        const auto display = object.value(QStringLiteral("display"));
        if (member.isDouble() && std::isfinite(member.toDouble()) &&
            (display.isUndefined() || display.isNull() || display.isString())) {
            return Decimal{.value = member.toDouble(),
                           .display = display.isString()
                                          ? std::optional(display.toString().toStdString())
                                          : std::nullopt};
        }
        break;
    }
    case FieldKind::Boolean:
        if (member.isBool()) {
            return Boolean{.value = member.toBool()};
        }
        break;
    case FieldKind::Date:
        if (member.isDouble() && std::isfinite(member.toDouble())) {
            return Date{.unixSeconds = unixDate(member.toDouble())};
        }
        break;
    }
    return std::nullopt;
}
} // namespace

FieldDescriptor Field::descriptor() const {
    return {.id = {.value = id}, .displayName = displayName, .kind = kind};
}
QJsonObject Field::toJson() const {
    return {{QStringLiteral("id"), QString::fromStdString(id)},
            {QStringLiteral("displayName"), QString::fromStdString(displayName)},
            {QStringLiteral("kind"), QString::fromUtf8(kindName(kind))}};
}
std::optional<Field> Field::fromJson(const QJsonObject &object) {
    const auto id = object.value(QStringLiteral("id"));
    const auto name = object.value(QStringLiteral("displayName"));
    const auto kind = fieldKind(object.value(QStringLiteral("kind")).toString().toStdString());
    if (!id.isString() || !name.isString() || !kind) {
        return std::nullopt;
    }
    return Field{.id = id.toString().toStdString(),
                 .displayName = name.toString().toStdString(),
                 .kind = *kind};
}
QJsonObject Fields::toJson() const {
    QJsonArray array;
    for (const auto &field : fields) {
        array.append(field.toJson());
    }
    return {{QStringLiteral("fields"), array}};
}
std::optional<Fields> Fields::fromJson(const QJsonObject &object) {
    const auto array = object.value(QStringLiteral("fields"));
    if (!array.isArray()) {
        return std::nullopt;
    }
    Fields result;
    for (const auto &item : array.toArray()) {
        if (const auto field = Field::fromJson(item.toObject())) {
            result.fields.push_back(*field);
        }
    }
    return result;
}
QJsonObject FieldRequest::toJson() const {
    return {{QStringLiteral("field"), QString::fromStdString(field)},
            {QStringLiteral("path"), QString::fromStdString(path)}};
}
std::optional<FieldRequest> FieldRequest::fromJson(const QJsonObject &object) {
    const auto field = object.value(QStringLiteral("field"));
    const auto path = object.value(QStringLiteral("path"));
    if (!field.isString() || !path.isString()) {
        return std::nullopt;
    }
    return FieldRequest{.field = field.toString().toStdString(),
                        .path = path.toString().toStdString()};
}
QJsonObject FieldValueDTO::toJson() const {
    return std::visit(
        [](const auto &item) -> QJsonObject {
            using T = std::decay_t<decltype(item)>;
            QJsonObject result;
            if constexpr (std::is_same_v<T, Text>) {
                result = {{QStringLiteral("kind"), QStringLiteral("text")},
                          {QStringLiteral("text"), QString::fromStdString(item.value)}};
            } else if constexpr (std::is_same_v<T, Number>) {
                result = {{QStringLiteral("kind"), QStringLiteral("number")},
                          {QStringLiteral("number"), static_cast<qint64>(item.value)}};
            } else if constexpr (std::is_same_v<T, Decimal>) {
                result = {{QStringLiteral("kind"), QStringLiteral("decimal")},
                          {QStringLiteral("decimal"), item.value}};
                if (item.display) {
                    result.insert(QStringLiteral("display"), QString::fromStdString(*item.display));
                }
            } else if constexpr (std::is_same_v<T, Boolean>) {
                result = {{QStringLiteral("kind"), QStringLiteral("boolean")},
                          {QStringLiteral("boolean"), item.value}};
            } else {
                result = {{QStringLiteral("kind"), QStringLiteral("date")},
                          {QStringLiteral("date"), wireDate(item.unixSeconds)}};
            }
            return result;
        },
        value);
}
std::optional<FieldValueDTO> FieldValueDTO::fromJson(const QJsonObject &object) {
    const auto kind = fieldKind(object.value(QStringLiteral("kind")).toString().toStdString());
    if (kind) {
        if (const auto value = decodeValue(object, *kind)) {
            return FieldValueDTO{.value = *value};
        }
    }
    return std::nullopt;
}
} // namespace tc4::pluginsdk
