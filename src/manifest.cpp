#include "tc4/pluginsdk/manifest.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>

#include <array>
#include <charconv>
#include <memory>
#include <utility>
#include <variant>

namespace tc4::pluginsdk {
namespace {
constexpr std::array<std::pair<PluginType, std::string_view>, 4> kTypeNames{{
    {PluginType::Packer, "packer"},
    {PluginType::FileSystem, "filesystem"},
    {PluginType::Viewer, "viewer"},
    {PluginType::Content, "content"},
}};

std::optional<std::string> requiredString(const QJsonObject &object, const char *key) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (!value.isString()) {
        return std::nullopt;
    }
    return value.toString().toStdString();
}

// An absent array is empty; a present one must hold strings.
std::optional<std::vector<std::string>> stringList(const QJsonObject &object, const char *key) {
    const QJsonValue value = object.value(QLatin1String(key));
    std::vector<std::string> list;
    if (value.isUndefined() || value.isNull()) {
        return list;
    }
    if (!value.isArray()) {
        return std::nullopt;
    }
    for (const auto &item : value.toArray()) {
        if (!item.isString()) {
            return std::nullopt;
        }
        list.push_back(item.toString().toStdString());
    }
    return list;
}

int component(std::string_view text) {
    int value = 0;
    const auto result =
        std::from_chars(std::to_address(text.begin()), std::to_address(text.end()), value);
    return result.ec == std::errc{} ? value : 0;
}
} // namespace

std::string_view wireName(PluginType type) {
    for (const auto &[value, name] : kTypeNames) {
        if (value == type) {
            return name;
        }
    }
    return "content";
}

std::optional<PluginType> pluginTypeNamed(std::string_view wireName) {
    for (const auto &[value, name] : kTypeNames) {
        if (name == wireName) {
            return value;
        }
    }
    return std::nullopt;
}

bool isSafeExecutableName(std::string_view name) {
    return !name.empty() && name != "." && name != ".." && name.size() <= kMaxExecutableNameBytes &&
           name.find('/') == std::string_view::npos && name.find('\0') == std::string_view::npos;
}

namespace {
std::variant<PluginManifest, std::string> parseManifestResult(const QByteArray &json) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) {
        return std::string("not a JSON object"); // l10n:exempt: diagnostic
    }
    const QJsonObject object = document.object();
    const auto id = requiredString(object, "id");
    if (!id) {
        return std::string("missing id"); // l10n:exempt: diagnostic
    }
    const auto displayName = requiredString(object, "displayName");
    if (!displayName) {
        return std::string("missing displayName"); // l10n:exempt: diagnostic
    }
    const auto version = requiredString(object, "version");
    if (!version) {
        return std::string("missing version"); // l10n:exempt: diagnostic
    }
    const auto typeNames = stringList(object, "types");
    if (!typeNames || typeNames->empty()) {
        return std::string("missing types"); // l10n:exempt: diagnostic
    }
    PluginManifest manifest;
    manifest.id = *id;
    manifest.displayName = *displayName;
    manifest.version = *version;
    if (const auto minHost = requiredString(object, "minHostVersion")) {
        manifest.minHostVersion = *minHost;
    }
    for (const auto &name : *typeNames) {
        const auto type = pluginTypeNamed(name);
        if (!type) {
            return "unknown type '" + name + "'"; // l10n:exempt: diagnostic
        }
        manifest.types.push_back(*type);
    }
    const auto extensions = stringList(object, "extensions");
    if (!extensions) {
        return std::string("extensions must be a list of strings"); // l10n:exempt: diagnostic
    }
    const auto schemes = stringList(object, "schemes");
    if (!schemes) {
        return std::string("schemes must be a list of strings"); // l10n:exempt: diagnostic
    }
    const auto fields = stringList(object, "fields");
    if (!fields) {
        return std::string("fields must be a list of strings"); // l10n:exempt: diagnostic
    }
    manifest.extensions = *extensions;
    manifest.schemes = *schemes;
    manifest.fields = *fields;

    const QJsonValue executableValue = object.value(QLatin1String("executable"));
    if (!executableValue.isUndefined() && !executableValue.isNull()) {
        if (!executableValue.isString()) {
            return std::string("executable must be a string"); // l10n:exempt: diagnostic
        }
        std::string executable = executableValue.toString().toStdString();
        if (!isSafeExecutableName(executable)) {
            return std::string("invalid executable"); // l10n:exempt: diagnostic
        }
        manifest.executable = std::move(executable);
    }
    return manifest;
}
} // namespace

std::optional<PluginManifest> parseManifest(const QByteArray &json) {
    auto result = parseManifestResult(json);
    if (auto *manifest = std::get_if<PluginManifest>(&result)) {
        return std::move(*manifest);
    }
    return std::nullopt;
}

std::optional<std::string> manifestProblem(const QByteArray &json) {
    auto result = parseManifestResult(json);
    if (auto *problem = std::get_if<std::string>(&result)) {
        return std::move(*problem);
    }
    return std::nullopt;
}

HostVersion HostVersion::parse(std::string_view text) {
    HostVersion version;
    for (int *part : {&version.majorVersion, &version.minorVersion, &version.patchVersion}) {
        const auto dot = text.find('.');
        *part = component(text.substr(0, dot));
        if (dot == std::string_view::npos) {
            break;
        }
        text.remove_prefix(dot + 1);
    }
    return version;
}

} // namespace tc4::pluginsdk
