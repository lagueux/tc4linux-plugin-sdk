#include "tc4/pluginsdk/file_system_plugin.hpp"

namespace tc4::pluginsdk {

DestinationProbe DestinationProbe::absent() noexcept {
    return DestinationProbe{.kind = Kind::Absent, .offset = std::nullopt};
}

DestinationProbe DestinationProbe::exists() noexcept {
    return DestinationProbe{.kind = Kind::Exists, .offset = std::nullopt};
}

DestinationProbe DestinationProbe::existsResumable(std::uint64_t offsetValue) noexcept {
    return DestinationProbe{.kind = Kind::ExistsResumable, .offset = offsetValue};
}

DestinationProbe DestinationProbe::unknown() noexcept {
    return DestinationProbe{.kind = Kind::Unknown, .offset = std::nullopt};
}

DestinationState DestinationProbe::toWire() const {
    switch (kind) {
    case Kind::Absent:
        return DestinationState{.state = "absent", .offset = std::nullopt};
    case Kind::Exists:
        return DestinationState{.state = "exists", .offset = std::nullopt};
    case Kind::ExistsResumable:
        return DestinationState{.state = "resumable", .offset = offset.value_or(0)};
    case Kind::Unknown:
        return DestinationState{.state = "unknown", .offset = std::nullopt};
    }
    return DestinationState{.state = "unknown", .offset = std::nullopt};
}

int fileSystemCapabilitiesOf(const FileSystemPlugin &plugin) noexcept {
    int caps = 0;
    if (dynamic_cast<const WritableFileSystem *>(&plugin) != nullptr) {
        caps |= fscap::write;
    }
    if (dynamic_cast<const DeletableFileSystem *>(&plugin) != nullptr) {
        caps |= fscap::remove;
    }
    if (dynamic_cast<const DirectoryCreatingFileSystem *>(&plugin) != nullptr) {
        caps |= fscap::makeDirectory;
    }
    if (dynamic_cast<const RenamableFileSystem *>(&plugin) != nullptr) {
        caps |= fscap::rename;
    }
    if (dynamic_cast<const ResumableFileSystem *>(&plugin) != nullptr) {
        caps |= fscap::resume;
    }
    return caps;
}

} // namespace tc4::pluginsdk
