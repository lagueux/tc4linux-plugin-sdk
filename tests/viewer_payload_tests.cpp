#include "tc4/pluginsdk/payloads.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>

namespace {
using namespace tc4::pluginsdk;
}

TEST_CASE("priority decides the winner, and the host can simply take the highest",
          "[pluginsdk][viewer]") {
    const std::vector priorities{ViewerPriority::Decline,
                                 ViewerPriority::Fallback,
                                 ViewerPriority::Preferred,
                                 ViewerPriority::Force};
    for (std::size_t index = 0; index < priorities.size(); ++index) {
        const ViewPriority value{.priority = priorities.at(index)};
        CHECK(value.toJson().value("priority").toInt(-1) == static_cast<int>(index));
        CHECK(decodePayload<ViewPriority>(encodePayload(value)) == value);
        if (index != 0) {
            CHECK(priorities.at(index - 1) < priorities.at(index));
        }
    }
    for (const auto &value : {QJsonValue(-1),
                              QJsonValue(4),
                              QJsonValue(1.5),
                              QJsonValue("2"),
                              QJsonValue(QJsonValue::Null)}) {
        CHECK_FALSE(ViewPriority::fromJson({{"priority", value}}));
    }
    CHECK_FALSE(ViewPriority::fromJson({}));
}

TEST_CASE("show options round-trip, and dropped Windows flags are simply absent",
          "[pluginsdk][viewer]") {
    CHECK(viewopt::wrapText == 1);
    CHECK(viewopt::fitToWindow == 2);
    CHECK(viewopt::fitLargerOnly == 4);
    CHECK(viewopt::center == 8);
    CHECK(viewopt::quickView == 16);
    for (const int flags : {0, 1, 2, 4, 8, 16, 31}) {
        const ViewFile file{
            .path = "/tmp/é.md", .prefix = QByteArray::fromHex("00ff01"), .options = flags};
        CHECK(decodePayload<ViewFile>(encodePayload(file)) == file);
        CHECK(file.toJson().value("prefix").toString() == "AP8B");
        CHECK(file.toJson().value("options").toInt(-1) == flags);
    }
    for (const auto &flags : {QJsonValue(-1), QJsonValue(32), QJsonValue(1.5), QJsonValue("1")}) {
        CHECK_FALSE(ViewFile::fromJson({{"path", "a"}, {"prefix", ""}, {"options", flags}}));
    }
    CHECK_FALSE(ViewFile::fromJson({{"path", "a"}, {"prefix", ""}}));
    CHECK_FALSE(ViewFile::fromJson({{"prefix", ""}, {"options", 0}}));
    CHECK_FALSE(ViewFile::fromJson({{"path", "a"}, {"prefix", "!bad!"}, {"options", 0}}));
    CHECK_FALSE(ViewFile::fromJson({{"path", "a"}, {"prefix", 1}, {"options", 0}}));
}

TEST_CASE("viewer content round-trips every host-renderable kind", "[pluginsdk][viewer]") {
    const std::vector contents{
        ViewContent{.kind = "text", .text = "snow ☃"},
        ViewContent{.kind = "html", .text = "<p>hello</p>"},
        ViewContent{.kind = "image", .data = QByteArray::fromHex("00ff01")},
        ViewContent{.kind = "pdf", .data = QByteArray("%PDF")},
        ViewContent{
            .kind = "properties",
            .properties =
                std::vector<ViewProperty>{{.group = "Camera", .name = "Model", .value = "A"},
                                          {.name = "Name", .value = "file"}}},
        ViewContent{.kind = "text", .text = ""},
        ViewContent{.kind = "image", .data = QByteArray{}},
        ViewContent{.kind = "properties", .properties = std::vector<ViewProperty>{}}};
    for (const auto &content : contents) {
        CHECK(decodePayload<ViewContent>(encodePayload(content)) == content);
    }
    CHECK(contents.at(2).toJson().value("data").toString() == "AP8B");
    const ViewProperty row{.group = "Lens", .name = "Model", .value = "é"};
    CHECK(decodePayload<ViewProperty>(encodePayload(row)) == row);
    CHECK_FALSE(ViewProperty::fromJson({{"name", "Name"}}));
    CHECK_FALSE(ViewProperty::fromJson({{"name", 1}, {"value", "v"}}));
    CHECK_FALSE(ViewProperty::fromJson({{"group", 1}, {"name", "n"}, {"value", "v"}}));
}

TEST_CASE("viewer payloads reject unknown kinds and malformed content", "[pluginsdk][viewer]") {
    for (const auto *kind : {"text", "html", "image", "pdf", "properties", "richText", "future"}) {
        CHECK_FALSE(ViewContent::fromJson({{"kind", kind}}));
        CHECK_FALSE(
            ViewContent::fromJson({{"kind", kind}, {"text", 1}, {"data", 1}, {"properties", 1}}));
    }
    CHECK_FALSE(ViewContent::fromJson({{"kind", "richText"}, {"data", "YWJj"}}));
    CHECK_FALSE(ViewContent::fromJson({{"kind", "image"}, {"data", "%%%"}}));
    CHECK_FALSE(ViewContent::fromJson({{"kind", "properties"}, {"properties", QJsonArray{1}}}));
    CHECK_FALSE(ViewContent::fromJson(
        {{"kind", "properties"}, {"properties", QJsonArray{QJsonObject{{"name", "n"}}}}}));
    CHECK_FALSE(decodePayload<ViewContent>("[]"));
    CHECK_FALSE(decodePayload<ViewContent>("{}"));
}
