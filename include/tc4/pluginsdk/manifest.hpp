#pragma once

#include <QByteArray>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tc4::pluginsdk {

// The four plugin categories (Plugin System §1) — native equivalents of TC's
// WCX/WFX/WLX/WDX. One bundle may implement several.
enum class PluginType : std::uint8_t { Packer, FileSystem, Viewer, Content };
[[nodiscard]] std::string_view wireName(PluginType type);
[[nodiscard]] std::optional<PluginType> pluginTypeNamed(std::string_view wireName);

// manifest.json inside a .tc4lplugin bundle (Plugin System §2): what the plugin
// is and what it declares, read before any of its code runs. The optional
// arrays decode as empty so lean manifests stay lean.
struct PluginManifest {
    std::string id; // reverse-DNS, unique per plugin
    std::string displayName;
    std::string version;                  // the plugin's own, "major.minor.patch"
    std::string minHostVersion = "0.1.0"; // the oldest host that can run it
    std::vector<PluginType> types;
    std::vector<std::string> extensions;   // packer: archive extensions served
    std::vector<std::string> schemes;      // file system: scheme names served
    std::vector<std::string> fields;       // content: field ids provided
    std::optional<std::string> executable; // optional leaf filename below Contents/Linux
    friend bool operator==(const PluginManifest &, const PluginManifest &) = default;
};
// Maximum UTF-8 byte length of a single path component on Linux and macOS.
inline constexpr std::size_t kMaxExecutableNameBytes = 255;
// True when `name` is one safe leaf filename (never empty, ".", "..", >255
// UTF-8 bytes, or containing '/' or NUL).
[[nodiscard]] bool isSafeExecutableName(std::string_view name);
// nullopt for anything a plugin must not run on: a missing id, name,
// version or type, an unknown type, a list key that is not a list of
// strings, an `executable` that is not a string or not a safe leaf name,
// or bytes that are not JSON.
[[nodiscard]] std::optional<PluginManifest> parseManifest(const QByteArray &json);
// Why `parseManifest` would refuse these bytes, named ("missing id", "unknown
// type 'dll'"); nullopt when it would not.
[[nodiscard]] std::optional<std::string> manifestProblem(const QByteArray &json);

// "1.2.3"-style version triple; anything missing parses as zero, extra
// components are ignored. Enough for min-host gating — not full semver.
struct HostVersion {
    int majorVersion = 0;
    int minorVersion = 0;
    int patchVersion = 0;
    [[nodiscard]] static HostVersion parse(std::string_view text);
    friend auto operator<=>(const HostVersion &, const HostVersion &) = default;
};

} // namespace tc4::pluginsdk
