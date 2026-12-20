#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace tc4::pluginsdk {
struct FieldId {
    std::string value;
    friend auto operator<=>(const FieldId &, const FieldId &) = default;
};
enum class FieldKind : std::uint8_t { Text, Number, Decimal, Boolean, Date };
[[nodiscard]] std::string_view kindName(FieldKind kind);
[[nodiscard]] std::optional<FieldKind> fieldKind(std::string_view name);

struct FieldDescriptor {
    FieldId id;
    std::string displayName;
    FieldKind kind = FieldKind::Text;
    friend bool operator==(const FieldDescriptor &, const FieldDescriptor &) = default;
};
struct Text {
    std::string value;
    friend bool operator==(const Text &, const Text &) = default;
};
struct Number {
    std::int64_t value = 0;
    friend bool operator==(const Number &, const Number &) = default;
};
struct Decimal {
    double value = 0;
    std::optional<std::string> display = std::nullopt;
    friend bool operator==(const Decimal &, const Decimal &) = default;
};
struct Boolean {
    bool value = false;
    friend bool operator==(const Boolean &, const Boolean &) = default;
};
struct Date {
    double unixSeconds = 0;
    friend bool operator==(const Date &, const Date &) = default;
};
using FieldValue = std::variant<Text, Number, Decimal, Boolean, Date>;
[[nodiscard]] std::optional<double> numericValue(const FieldValue &value);
} // namespace tc4::pluginsdk
