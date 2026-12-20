#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

// How a number is read off the wire, in one place. JSON has one number type
// and the published wire types each field (Int, Int64, UInt64, UInt16,
// Date): a value that is not a number, not whole where the type is, or
// outside the type's range refuses the payload. Nothing here converts a
// floating-point value that was not checked first.
namespace tc4::pluginsdk::wire_numbers {

inline constexpr std::int64_t kLargestSize = std::numeric_limits<std::int64_t>::max();
inline constexpr std::int64_t kLargestCount = std::numeric_limits<std::int32_t>::max();
inline constexpr std::int64_t kSmallestCount = std::numeric_limits<std::int32_t>::min();
inline constexpr std::int64_t kSmallestHandle = std::numeric_limits<std::int64_t>::min();
inline constexpr std::int64_t kLargestPermissions = std::numeric_limits<std::uint16_t>::max();

// A whole number within [least, most], or nothing.
[[nodiscard]] inline std::optional<std::int64_t>
wholeIn(const QJsonValue &value, std::int64_t least, std::int64_t most) {
    // Two different fallbacks tell "not a whole Int64" from either end of it.
    const qint64 whole = value.toInteger(std::numeric_limits<qint64>::min());
    if (!value.isDouble() || whole != value.toInteger(std::numeric_limits<qint64>::max()) ||
        whole < least || whole > most) {
        return std::nullopt;
    }
    return whole;
}

[[nodiscard]] inline bool isMissing(const QJsonValue &value) {
    return value.isUndefined() || value.isNull();
}

// A field that must be there.
template <typename T>
[[nodiscard]] std::optional<T>
requiredWhole(const QJsonObject &object, const char *key, std::int64_t least, std::int64_t most) {
    const auto whole = wholeIn(object.value(QLatin1String(key)), least, most);
    if (!whole) {
        return std::nullopt;
    }
    return static_cast<T>(*whole);
}

// A field that may be absent or null, which leaves `out` alone. False when
// it is there and is not a whole number in range.
template <typename T>
[[nodiscard]] bool optionalWhole(const QJsonObject &object,
                                 const char *key,
                                 std::int64_t least,
                                 std::int64_t most,
                                 std::optional<T> &out) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (isMissing(value)) {
        return true;
    }
    const auto whole = wholeIn(value, least, most);
    if (!whole) {
        return false;
    }
    out = static_cast<T>(*whole);
    return true;
}

// An optional date, in the wire's seconds: any finite number.
[[nodiscard]] inline bool
optionalSeconds(const QJsonObject &object, const char *key, std::optional<double> &out) {
    const QJsonValue value = object.value(QLatin1String(key));
    if (isMissing(value)) {
        return true;
    }
    if (!value.isDouble() || !std::isfinite(value.toDouble())) {
        return false;
    }
    out = value.toDouble();
    return true;
}

} // namespace tc4::pluginsdk::wire_numbers
