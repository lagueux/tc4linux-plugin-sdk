#pragma once

#include "tc4/pluginsdk/host_services.hpp"
#include "tc4/pluginsdk/payloads.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace tc4::pluginsdk {

// Callback receiving streamed archive entries. Returns false once cancelled or pipe broken.
using ArchiveEntrySink = std::function<bool(ArchiveEntry)>;

struct PackerOptions {
    bool savePaths = true;
    std::optional<int> compressionLevel = std::nullopt;
    friend bool operator==(const PackerOptions &, const PackerOptions &) = default;
};

// Read-only archive/packer plugin (WCX equivalent).
class PackerPlugin {
  public:
    PackerPlugin() = default;
    virtual ~PackerPlugin() = default;
    PackerPlugin(const PackerPlugin &) = delete;
    PackerPlugin &operator=(const PackerPlugin &) = delete;
    PackerPlugin(PackerPlugin &&) = delete;
    PackerPlugin &operator=(PackerPlugin &&) = delete;

    // Archive filename extensions served without leading dot (e.g. {"mht", "mhtml"}).
    [[nodiscard]] virtual std::vector<std::string> extensions() const = 0;

    virtual void listEntries(const std::string &archivePath,
                             const ArchiveEntrySink &sink,
                             HostServices &services) = 0;

    virtual void extract(const std::string &archivePath,
                         const std::string &entryPath,
                         const std::string &destinationPath,
                         HostServices &services) = 0;
};

// Writable archive/packer plugin (derives pkcap::create automatically).
class WritablePackerPlugin : public PackerPlugin {
  public:
    virtual void pack(const std::string &archivePath,
                      const std::vector<PackInput> &files,
                      const PackerOptions &options,
                      HostServices &services) = 0;
};

// Returns pkcap::create iff plugin implements WritablePackerPlugin, else 0.
[[nodiscard]] int packerCapabilitiesOf(const PackerPlugin &plugin) noexcept;

} // namespace tc4::pluginsdk
