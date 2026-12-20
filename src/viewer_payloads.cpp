#include "tc4/pluginsdk/payloads.hpp"

#include <QJsonArray>

namespace tc4::pluginsdk {
namespace {
std::optional<QByteArray> decodeBytes(const QJsonValue &value) {
    if (!value.isString()) {
        return std::nullopt;
    }
    const auto result = QByteArray::fromBase64Encoding(value.toString().toUtf8(),
                                                       QByteArray::AbortOnBase64DecodingErrors);
    if (!result) {
        return std::nullopt;
    }
    return *result;
}
} // namespace

QJsonObject ViewFile::toJson() const {
    return {{QStringLiteral("path"), QString::fromStdString(path)},
            {QStringLiteral("prefix"), QString::fromLatin1(prefix.toBase64())},
            {QStringLiteral("options"), options}};
}
std::optional<ViewFile> ViewFile::fromJson(const QJsonObject &object) {
    const auto path = object.value(QStringLiteral("path"));
    const auto prefix = decodeBytes(object.value(QStringLiteral("prefix")));
    const auto options = object.value(QStringLiteral("options")).toInteger(-1);
    constexpr int kKnownOptions = viewopt::wrapText | viewopt::fitToWindow |
                                  viewopt::fitLargerOnly | viewopt::center | viewopt::quickView;
    if (!path.isString() || !prefix || options < 0 || (options & ~kKnownOptions) != 0) {
        return std::nullopt;
    }
    return ViewFile{.path = path.toString().toStdString(),
                    .prefix = *prefix,
                    .options = static_cast<int>(options)};
}
QJsonObject ViewPriority::toJson() const {
    return {{QStringLiteral("priority"), static_cast<int>(priority)}};
}
std::optional<ViewPriority> ViewPriority::fromJson(const QJsonObject &object) {
    const auto priority = object.value(QStringLiteral("priority")).toInteger(-1);
    if (priority < 0 || priority > static_cast<int>(ViewerPriority::Force)) {
        return std::nullopt;
    }
    return ViewPriority{.priority = static_cast<ViewerPriority>(priority)};
}
QJsonObject ViewProperty::toJson() const {
    QJsonObject object{{QStringLiteral("name"), QString::fromStdString(name)},
                       {QStringLiteral("value"), QString::fromStdString(value)}};
    if (group) {
        object.insert(QStringLiteral("group"), QString::fromStdString(*group));
    }
    return object;
}
std::optional<ViewProperty> ViewProperty::fromJson(const QJsonObject &object) {
    const auto group = object.value(QStringLiteral("group"));
    const auto name = object.value(QStringLiteral("name"));
    const auto value = object.value(QStringLiteral("value"));
    if (!name.isString() || !value.isString() ||
        !(group.isUndefined() || group.isNull() || group.isString())) {
        return std::nullopt;
    }
    return ViewProperty{.group = group.isString() ? std::optional(group.toString().toStdString())
                                                  : std::nullopt,
                        .name = name.toString().toStdString(),
                        .value = value.toString().toStdString()};
}
QJsonObject ViewContent::toJson() const {
    QJsonObject object{{QStringLiteral("kind"), QString::fromStdString(kind)}};
    if (text) {
        object.insert(QStringLiteral("text"), QString::fromStdString(*text));
    }
    if (data) {
        object.insert(QStringLiteral("data"), QString::fromLatin1(data->toBase64()));
    }
    if (properties) {
        QJsonArray array;
        for (const auto &row : *properties) {
            array.append(row.toJson());
        }
        object.insert(QStringLiteral("properties"), array);
    }
    return object;
}
std::optional<ViewContent> ViewContent::fromJson(const QJsonObject &object) {
    ViewContent result{.kind = object.value(QStringLiteral("kind")).toString().toStdString()};
    if (result.kind == "text" || result.kind == "html") {
        const auto text = object.value(QStringLiteral("text"));
        if (!text.isString()) {
            return std::nullopt;
        }
        result.text = text.toString().toStdString();
    } else if (result.kind == "image" || result.kind == "pdf") {
        result.data = decodeBytes(object.value(QStringLiteral("data")));
        if (!result.data) {
            return std::nullopt;
        }
    } else if (result.kind == "properties") {
        const auto properties = object.value(QStringLiteral("properties"));
        if (!properties.isArray()) {
            return std::nullopt;
        }
        result.properties.emplace();
        for (const auto &item : properties.toArray()) {
            const auto row = ViewProperty::fromJson(item.toObject());
            if (!row) {
                return std::nullopt;
            }
            result.properties->push_back(*row);
        }
    } else {
        return std::nullopt;
    }
    return result;
}
} // namespace tc4::pluginsdk
