#include "tc4/pluginsdk/packer_plugin.hpp"

namespace tc4::pluginsdk {

int packerCapabilitiesOf(const PackerPlugin &plugin) noexcept {
    return dynamic_cast<const WritablePackerPlugin *>(&plugin) != nullptr ? pkcap::create : 0;
}

} // namespace tc4::pluginsdk
