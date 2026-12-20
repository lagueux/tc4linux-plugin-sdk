#include "tc4/pluginsdk/manifest.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace tc4::pluginsdk;

// Scenario source: tc4mac TCPluginSDKTests.manifestDecoding,
// PluginRegistryTests.manifestDecoding / versionCompare.

// NOLINTBEGIN(bugprone-unchecked-optional-access): every access follows a
// REQUIRE(has_value()) the check cannot see through (Catch2's decomposer)

TEST_CASE("a manifest decodes with every field, and a lean one with the defaults",
          "[pluginsdk][manifest]") {
    const auto full = parseManifest(R"({
        "id": "com.example.sevenzip", "displayName": "7-Zip", "version": "1.2.3",
        "minHostVersion": "1.0.0", "types": ["packer", "content"],
        "extensions": ["7z"], "schemes": [], "fields": ["packed.ratio"]})");
    REQUIRE(full.has_value());
    CHECK(full->id == "com.example.sevenzip");
    CHECK(full->displayName == "7-Zip");
    CHECK(full->version == "1.2.3");
    CHECK(full->minHostVersion == "1.0.0");
    CHECK(full->types == std::vector<PluginType>{PluginType::Packer, PluginType::Content});
    CHECK(full->extensions == std::vector<std::string>{"7z"});
    CHECK(full->fields == std::vector<std::string>{"packed.ratio"});

    const auto lean = parseManifest(
        R"({"id": "com.example.fs", "displayName": "FS", "version": "0.1", "types": ["filesystem"]})");
    REQUIRE(lean.has_value());
    CHECK(lean->minHostVersion == "0.1.0");
    CHECK(lean->extensions.empty());
    CHECK(lean->schemes.empty());
    CHECK(lean->fields.empty());
}

TEST_CASE("a manifest a plugin must not run on is refused: missing fields, unknown types",
          "[pluginsdk][manifest]") {
    CHECK_FALSE(parseManifest(R"({"displayName": "x", "version": "1", "types": ["viewer"]})"));
    CHECK_FALSE(parseManifest(R"({"id": "a", "version": "1", "types": ["viewer"]})"));
    CHECK_FALSE(parseManifest(R"({"id": "a", "displayName": "x", "types": ["viewer"]})"));
    CHECK_FALSE(parseManifest(R"({"id": "a", "displayName": "x", "version": "1"})"));
    CHECK_FALSE(parseManifest(R"({"id": "a", "displayName": "x", "version": "1", "types": []})"));
    CHECK_FALSE(
        parseManifest(R"({"id": "a", "displayName": "x", "version": "1", "types": ["dll"]})"));
    CHECK_FALSE(parseManifest(
        R"({"id": "a", "displayName": "x", "version": "1", "types": ["viewer"], "extensions": "7z"})"));
    CHECK_FALSE(parseManifest("[]"));
    CHECK_FALSE(parseManifest("not json"));
}

TEST_CASE("plugin types spell as the published enum", "[pluginsdk][manifest]") {
    CHECK(wireName(PluginType::FileSystem) == "filesystem");
    CHECK(pluginTypeNamed("packer") == PluginType::Packer);
    CHECK_FALSE(pluginTypeNamed("wcx").has_value());
}

TEST_CASE("host versions compare as triples; missing parts are zero, extras ignored",
          "[pluginsdk][manifest]") {
    CHECK(HostVersion::parse("1.2.3") ==
          HostVersion{.majorVersion = 1, .minorVersion = 2, .patchVersion = 3});
    CHECK(HostVersion::parse("1.2") ==
          HostVersion{.majorVersion = 1, .minorVersion = 2, .patchVersion = 0});
    CHECK(HostVersion::parse("1.2.3.4") ==
          HostVersion{.majorVersion = 1, .minorVersion = 2, .patchVersion = 3});
    CHECK(HostVersion::parse("") == HostVersion{});
    CHECK(HostVersion::parse("1.10.0") > HostVersion::parse("1.9.9"));
    CHECK(HostVersion::parse("1.2") < HostVersion::parse("1.2.1"));
    CHECK(HostVersion::parse("2") > HostVersion::parse("1.99.99"));
    CHECK(HostVersion::parse("x.y") == HostVersion{});
}

TEST_CASE("manifest executable decodes when present and stays absent when omitted or null",
          "[pluginsdk][manifest]") {
    const QByteArray withKey = R"({
        "id": "com.example.demo", "displayName": "Demo", "version": "1.0.0",
        "types": ["content"], "executable": "sevenzip-plugin"})";
    CHECK_FALSE(manifestProblem(withKey).has_value());
    const auto parsed = parseManifest(withKey);
    REQUIRE(parsed.has_value());
    CHECK(parsed->executable == std::optional<std::string>("sevenzip-plugin"));

    // Labelled regression pins: absent and explicit null decode as absent.
    const QByteArray omitted =
        R"({"id": "com.example.demo", "displayName": "Demo", "version": "1.0.0", "types": ["content"]})";
    CHECK_FALSE(manifestProblem(omitted).has_value());
    const auto withoutKey = parseManifest(omitted);
    REQUIRE(withoutKey.has_value());
    CHECK_FALSE(withoutKey->executable.has_value());

    const QByteArray nullKey = R"({
        "id": "com.example.demo", "displayName": "Demo", "version": "1.0.0",
        "types": ["content"], "executable": null})";
    CHECK_FALSE(manifestProblem(nullKey).has_value());
    const auto withNull = parseManifest(nullKey);
    REQUIRE(withNull.has_value());
    CHECK_FALSE(withNull->executable.has_value());
}

TEST_CASE("manifest refuses non-string and unsafe executable names with pinned diagnostics",
          "[pluginsdk][manifest]") {
    const auto wrap = [](const std::string &rawValue) {
        return QByteArray::fromStdString(
            R"({"id": "com.example.demo", "displayName": "Demo", "version": "1.0.0", "types": ["content"], "executable": )" +
            rawValue + "}");
    };

    for (const char *nonString : {"123", "true", R"(["Demo"])", "{}"}) {
        const QByteArray json = wrap(nonString);
        CHECK_FALSE(parseManifest(json).has_value());
        CHECK(manifestProblem(json) == std::optional<std::string>("executable must be a string"));
    }

    const std::string ascii255(kMaxExecutableNameBytes, 'a');
    const std::string ascii256(kMaxExecutableNameBytes + 1, 'a');
    // UTF-8 byte boundary: "é" is 2 UTF-8 bytes (127 * 2 = 254 <= 255; 128 * 2 = 256 > 255).
    std::string utf8Bytes254;
    for (int i = 0; i < 127; ++i) {
        utf8Bytes254 += "\xC3\xA9";
    }
    const std::string utf8Bytes256 = utf8Bytes254 + "\xC3\xA9";

    CHECK(isSafeExecutableName("Demo"));
    CHECK(isSafeExecutableName(ascii255));
    CHECK(isSafeExecutableName(utf8Bytes254));
    CHECK_FALSE(isSafeExecutableName(""));
    CHECK_FALSE(isSafeExecutableName("."));
    CHECK_FALSE(isSafeExecutableName(".."));
    CHECK_FALSE(isSafeExecutableName("../outside"));
    CHECK_FALSE(isSafeExecutableName("/bin/sh"));
    CHECK_FALSE(isSafeExecutableName("sub/Demo"));
    CHECK_FALSE(isSafeExecutableName("Demo/"));
    CHECK_FALSE(isSafeExecutableName(std::string_view("foo\0bar", 7)));
    CHECK_FALSE(isSafeExecutableName(ascii256));
    CHECK_FALSE(isSafeExecutableName(utf8Bytes256));

    for (const std::string &valid : {std::string("Demo"), ascii255, utf8Bytes254}) {
        const QByteArray json = wrap("\"" + valid + "\"");
        CHECK_FALSE(manifestProblem(json).has_value());
        const auto parsed = parseManifest(json);
        REQUIRE(parsed.has_value());
        CHECK(parsed->executable == std::optional<std::string>(valid));
    }

    for (const std::string &unsafe : {std::string(R"("")"),
                                      std::string(R"(".")"),
                                      std::string(R"("..")"),
                                      std::string(R"("../outside")"),
                                      std::string(R"("/bin/sh")"),
                                      std::string(R"("sub/Demo")"),
                                      std::string(R"("Demo/")"),
                                      std::string(R"("foo\u0000bar")"),
                                      "\"" + ascii256 + "\"",
                                      "\"" + utf8Bytes256 + "\""}) {
        const QByteArray json = wrap(unsafe);
        CHECK_FALSE(parseManifest(json).has_value());
        CHECK(manifestProblem(json) == std::optional<std::string>("invalid executable"));
    }

    // Existing diagnostic precedence stays intact: missing required keys report first.
    const QByteArray missingIdAndBadExe =
        R"({"displayName": "Demo", "version": "1.0.0", "types": ["content"], "executable": "../outside"})";
    CHECK(manifestProblem(missingIdAndBadExe) == std::optional<std::string>("missing id"));
}

// NOLINTEND(bugprone-unchecked-optional-access)
