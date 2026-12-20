#include "tc4/pluginsdk/payloads.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>

#include <limits>

namespace {
using namespace tc4::pluginsdk;
}
TEST_CASE("field descriptor DTO round-trips through the wire type", "[pluginsdk][content]") {
    for (const auto kind : {FieldKind::Text,
                            FieldKind::Number,
                            FieldKind::Decimal,
                            FieldKind::Boolean,
                            FieldKind::Date}) {
        const Field field{.id = "example.field", .displayName = "Field", .kind = kind};
        CHECK(decodePayload<Field>(encodePayload(field)) == field);
        CHECK(field.descriptor() == FieldDescriptor{.id = {.value = "example.field"},
                                                    .displayName = "Field",
                                                    .kind = kind});
        CHECK(decodePayload<Fields>(encodePayload(Fields{.fields = {field}})) ==
              Fields{.fields = {field}});
    }
    const FieldRequest request{.field = "example.field", .path = "/tmp/é.txt"};
    CHECK(decodePayload<FieldRequest>(encodePayload(request)) == request);
    CHECK_FALSE(FieldRequest::fromJson({}));
    CHECK_FALSE(Fields::fromJson({}));
}
TEST_CASE("field value DTO round-trips every value kind", "[pluginsdk][content]") {
    const std::vector<FieldValue> values{Text{.value = "snow ☃"},
                                         Text{},
                                         Number{.value = -42},
                                         Number{.value = std::numeric_limits<std::int64_t>::min()},
                                         Number{.value = std::numeric_limits<std::int64_t>::max()},
                                         Decimal{.value = 12.192768, .display = "12.2 MP"},
                                         Decimal{.value = 0.125},
                                         Decimal{.value = -1.25, .display = ""},
                                         Boolean{.value = true},
                                         Boolean{.value = false},
                                         Date{.unixSeconds = kReferenceDateUnixSeconds + 1.5},
                                         Date{.unixSeconds = -42.5}};
    for (const auto &value : values) {
        const FieldValueDTO dto{.value = value};
        CHECK(decodePayload<FieldValueDTO>(encodePayload(dto)) == dto);
    }
    CHECK(FieldValueDTO{.value = Date{.unixSeconds = kReferenceDateUnixSeconds + 1.5}}
              .toJson()
              .value("date")
              .toDouble() == 1.5);
    CHECK(numericValue(Number{.value = -42}) == -42.0);
    CHECK(numericValue(Decimal{.value = 1.25, .display = "display"}) == 1.25);
    CHECK(numericValue(Boolean{.value = true}) == 1.0);
    CHECK(numericValue(Boolean{.value = false}) == 0.0);
    CHECK_FALSE(numericValue(Text{.value = "12"}));
    CHECK_FALSE(numericValue(Date{}));
}
TEST_CASE("an unknown descriptor kind decodes to nil rather than crashing",
          "[pluginsdk][content][bad-kind]") {
    const QJsonObject bad{{"id", "bad"}, {"displayName", "Bad"}, {"kind", "colour"}};
    CHECK_FALSE(Field::fromJson(bad));
    const Field good{.id = "good", .displayName = "Good", .kind = FieldKind::Text};
    const auto fields = Fields::fromJson({{"fields", QJsonArray{bad, good.toJson()}}});
    REQUIRE(fields);
    CHECK(fields.value_or(Fields{}).fields == std::vector{good});
    CHECK_FALSE(Field::fromJson({{"id", 1}, {"displayName", "Bad"}, {"kind", "text"}}));
    CHECK_FALSE(FieldValueDTO::fromJson(bad));
}
TEST_CASE("content payloads reject missing and wrongly typed values", "[pluginsdk][content]") {
    for (const auto *kind : {"text", "number", "decimal", "boolean", "date"}) {
        CHECK_FALSE(FieldValueDTO::fromJson({{"kind", kind}}));
        CHECK_FALSE(FieldValueDTO::fromJson({{"kind", kind}, {kind, QJsonArray{}}}));
    }
    CHECK_FALSE(FieldValueDTO::fromJson({{"kind", "number"}, {"number", 1.25}}));
    CHECK_FALSE(FieldValueDTO::fromJson({{"kind", "number"}, {"number", 1e30}}));
    CHECK_FALSE(
        FieldValueDTO::fromJson({{"kind", "decimal"}, {"decimal", 1.25}, {"display", false}}));
    CHECK_FALSE(decodePayload<FieldValueDTO>(QByteArray{}));
    CHECK_FALSE(decodePayload<FieldValueDTO>("[]"));
    CHECK_FALSE(decodePayload<FieldValueDTO>("{}"));
}
