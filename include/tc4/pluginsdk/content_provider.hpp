#pragma once

#include "tc4/pluginsdk/content.hpp"
#include "tc4/pluginsdk/host_services.hpp"

#include <optional>
#include <string>
#include <vector>

namespace tc4::pluginsdk {

// Content / custom-column provider (WDX equivalent).
class ContentProvider {
  public:
    ContentProvider() = default;
    virtual ~ContentProvider() = default;
    ContentProvider(const ContentProvider &) = delete;
    ContentProvider &operator=(const ContentProvider &) = delete;
    ContentProvider(ContentProvider &&) = delete;
    ContentProvider &operator=(ContentProvider &&) = delete;

    [[nodiscard]] virtual std::vector<FieldDescriptor> fields() const = 0;

    // Return std::nullopt when the field does not apply to filePath (host renders blank).
    virtual std::optional<FieldValue> value(const FieldId &field,
                                            const std::string &filePath,
                                            HostServices &services) = 0;
};

} // namespace tc4::pluginsdk
