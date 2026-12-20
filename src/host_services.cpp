#include "tc4/pluginsdk/host_services.hpp"

namespace tc4::pluginsdk {

void HostServices::requireServices(int requiredMask) const {
    if ((grantedServices() & requiredMask) != requiredMask) {
        throw PluginError(ErrorKind::NotSupported, "The host does not offer this service.");
    }
}

void HostServices::throwIfCancelled() const {
    if (isCancelled()) {
        throw PluginError(ErrorKind::Cancelled, {});
    }
}

} // namespace tc4::pluginsdk
