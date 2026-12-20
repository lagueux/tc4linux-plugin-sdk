#include "tc4/pluginsdk/viewer_plugin.hpp"

#include <type_traits>
#include <utility>

namespace tc4::pluginsdk {

ViewerContent ViewerContent::text(std::string value) {
    return ViewerContent{.value = Text{.text = std::move(value)}};
}

ViewerContent ViewerContent::html(std::string value) {
    return ViewerContent{.value = Html{.html = std::move(value)}};
}

ViewerContent ViewerContent::image(QByteArray data) {
    return ViewerContent{.value = Image{.data = std::move(data)}};
}

ViewerContent ViewerContent::pdf(QByteArray data) {
    return ViewerContent{.value = Pdf{.data = std::move(data)}};
}

ViewerContent ViewerContent::properties(std::vector<ViewProperty> rows) {
    return ViewerContent{.value = Properties{.rows = std::move(rows)}};
}

ViewContent ViewerContent::toWire() const {
    return std::visit(
        [](const auto &item) -> ViewContent {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, Text>) {
                return ViewContent{.kind = "text", .text = item.text};
            } else if constexpr (std::is_same_v<T, Html>) {
                return ViewContent{.kind = "html", .text = item.html};
            } else if constexpr (std::is_same_v<T, Image>) {
                return ViewContent{.kind = "image", .data = item.data};
            } else if constexpr (std::is_same_v<T, Pdf>) {
                return ViewContent{.kind = "pdf", .data = item.data};
            } else {
                return ViewContent{.kind = "properties", .properties = item.rows};
            }
        },
        value);
}

} // namespace tc4::pluginsdk
