#include "tc4/pluginsdk/host_services.hpp"
#include "tc4/pluginsdk/payloads.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>

#include <array>
#include <string>
#include <vector>

namespace {
using namespace tc4::pluginsdk;

class CancelServices final : public HostServices {
  public:
    std::vector<Progress> reports;
    std::vector<LogEvent> logs;
    bool report(const Progress &progress) override {
        reports.push_back(progress);
        return reports.size() < 2;
    }
    void log(const LogEvent &event) override { logs.push_back(event); }
    std::optional<std::string> request(const Prompt & /*prompt*/) override { return {}; }
    std::optional<std::string> secret(const SecretOperation & /*operation*/) override { return {}; }
};

void packWithProgress(const Pack &job, HostServices &services) {
    const std::size_t total = job.files.size();
    for (std::size_t idx = 0; idx < total; ++idx) {
        const int percent = total == 0 ? 100 : static_cast<int>((idx * 100) / total);
        if (!services.report({.source = job.files[idx].pathInArchive, .percent = percent})) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
    }
}
} // namespace

TEST_CASE("packer payloads round-trip the published JSON fields", "[pluginsdk][packer]") {
    const ArchiveEntry entry{.path = "deep/file",
                             .size = 1234,
                             .packedSize = 789,
                             .modifiedUnixSeconds = 1'790'467'200.5,
                             .isEncrypted = true,
                             .method = "Deflate"};
    CHECK(decodePayload<ArchiveEntry>(encodePayload(entry)) == entry);
    CHECK(entry.toJson().value("modified").toDouble() == 812'160'000.5);
    const ArchiveEntries entries{.entries = {entry, {.path = "folder", .isDirectory = true}}};
    CHECK(decodePayload<ArchiveEntries>(encodePayload(entries)) == entries);
    const Extract extract{.archive = "/page.mht", .entry = "deep/file", .destination = "/scratch"};
    CHECK(decodePayload<Extract>(encodePayload(extract)) == extract);
    const PackInput input{.source = "/original", .pathInArchive = "deep/file"};
    CHECK(decodePayload<PackInput>(encodePayload(input)) == input);
    const Pack pack{
        .archive = "/page.mht", .files = {input}, .savePaths = false, .compressionLevel = 7};
    CHECK(decodePayload<Pack>(encodePayload(pack)) == pack);
    const auto defaults =
        Pack::fromJson({{"archive", "/empty"}, {"files", QJsonArray{}}, {"savePaths", true}});
    REQUIRE(defaults.has_value());
    if (defaults.has_value()) {
        CHECK_FALSE(defaults->compressionLevel.has_value());
    }
    const auto lean = ArchiveEntry::fromJson({{"path", "unknown"}, {"isDirectory", false}});
    REQUIRE(lean.has_value());
    if (lean.has_value()) {
        CHECK_FALSE(lean->isEncrypted);
        CHECK_FALSE(lean->size.has_value());
        CHECK_FALSE(lean->packedSize.has_value());
        CHECK_FALSE(lean->modifiedUnixSeconds.has_value());
        CHECK_FALSE(lean->method.has_value());
    }
    for (const auto &invalid :
         {QJsonObject{},
          QJsonObject{{"path", "x"}},
          QJsonObject{{"path", "x"}, {"isDirectory", false}, {"size", -1}},
          QJsonObject{{"path", "x"}, {"isDirectory", false}, {"size", 1.5}},
          QJsonObject{{"path", "x"}, {"isDirectory", false}, {"isEncrypted", "no"}}}) {
        CHECK_FALSE(ArchiveEntry::fromJson(invalid).has_value());
    }
    CHECK_FALSE(ArchiveEntries::fromJson({{"entries", QJsonArray{42}}}).has_value());
    CHECK_FALSE(Extract::fromJson({{"archive", "a"}}).has_value());
    CHECK_FALSE(PackInput::fromJson({{"source", "s"}}).has_value());
    CHECK_FALSE(Pack::fromJson({}).has_value());
    auto invalid = pack.toJson();
    invalid.insert("compressionLevel", 1.5);
    CHECK_FALSE(Pack::fromJson(invalid).has_value());
}

TEST_CASE("capabilities are independent bits, so the UI can gate each action",
          "[pluginsdk][packer]") {
    const std::array bits{pkcap::create,
                          pkcap::modify,
                          pkcap::remove,
                          pkcap::multipleFiles,
                          pkcap::options,
                          pkcap::detectByContent,
                          pkcap::searchable,
                          pkcap::encrypt,
                          pkcap::solid,
                          pkcap::multiVolume};
    const std::array published{1, 2, 4, 8, 16, 32, 64, 128, 256, 512};
    CHECK(bits == published);
    int unionOfBits = 0;
    for (const int bit : bits) {
        CHECK((unionOfBits & bit) == 0);
        unionOfBits |= bit;
    }
    CHECK(unionOfBits == 1023);
}

TEST_CASE("packing reports progress and stops the moment the host says cancel",
          "[pluginsdk][packer][cancel]") {
    const Pack job{.archive = "/tmp/page.mht",
                   .files = {{.source = "/tmp/first.txt", .pathInArchive = "a.txt"},
                             {.source = "/tmp/second.txt", .pathInArchive = "b.txt"}}};
    CancelServices services;
    try {
        packWithProgress(job, services);
        FAIL("expected cancellation");
    } catch (const PluginError &error) {
        CHECK(error.kind() == ErrorKind::Cancelled);
    }
    REQUIRE(services.reports.size() == 2);
    CHECK(services.reports[0].source == "a.txt");
    CHECK(services.reports[0].percent == 0);
    CHECK(services.reports[1].source == "b.txt");
    CHECK(services.reports[1].percent == 50);
    CHECK(services.logs.empty());

    NoHostServices defaults;
    CHECK(defaults.report({.source = "file"}));
    CHECK(defaults.keepAlive());
    CHECK(defaults.grantedServices() == 0);
    CHECK_FALSE(defaults.supportsKeepAlive());
    CHECK_FALSE(defaults.supportsCancellation());
    CHECK_FALSE(defaults.isCancelled());
    CHECK_THROWS_AS(defaults.requireServices(hostsvc::singleReplyKeepAlive), PluginError);
    defaults.log({.message = "ignored"});
    CHECK_FALSE(defaults.request({}).has_value());
    CHECK_FALSE(defaults.secret({.connection = "sample"}).has_value());
}
