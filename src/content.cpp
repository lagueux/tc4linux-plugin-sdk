#include "tc4/pluginsdk/content.hpp"

#include <array>
#include <utility>

namespace tc4::pluginsdk {
namespace {
constexpr std::array kKinds{std::pair{FieldKind::Text, std::string_view("text")},
                            std::pair{FieldKind::Number, std::string_view("number")},
                            std::pair{FieldKind::Decimal, std::string_view("decimal")},
                            std::pair{FieldKind::Boolean, std::string_view("boolean")},
                            std::pair{FieldKind::Date, std::string_view("date")}};
}
std::string_view kindName(FieldKind kind) {
    for (const auto &[value, name] : kKinds) {
        if (value == kind) {
            return name;
        }
    }
    return {};
}
std::optional<FieldKind> fieldKind(std::string_view name) {
    for (const auto &[value, candidate] : kKinds) {
        if (candidate == name) {
            return value;
        }
    }
    return std::nullopt;
}
std::optional<double> numericValue(const FieldValue &value) {
    if (const auto *number = std::get_if<Number>(&value)) {
        return static_cast<double>(number->value);
    }
    if (const auto *decimal = std::get_if<Decimal>(&value)) {
        return decimal->value;
    }
    if (const auto *boolean = std::get_if<Boolean>(&value)) {
        return boolean->value ? 1.0 : 0.0;
    }
    return std::nullopt;
}
} // namespace tc4::pluginsdk
