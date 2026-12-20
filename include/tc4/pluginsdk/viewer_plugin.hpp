#pragma once

#include "tc4/pluginsdk/host_services.hpp"
#include "tc4/pluginsdk/payloads.hpp"

#include <QByteArray>

#include <string>
#include <variant>
#include <vector>

namespace tc4::pluginsdk {

// Strongly typed host-renderable viewer output (eliminates invalid wire kinds).
struct ViewerContent {
    struct Text {
        std::string text;
        friend bool operator==(const Text &, const Text &) = default;
    };
    struct Html {
        std::string html;
        friend bool operator==(const Html &, const Html &) = default;
    };
    struct Image {
        QByteArray data;
        friend bool operator==(const Image &, const Image &) = default;
    };
    struct Pdf {
        QByteArray data;
        friend bool operator==(const Pdf &, const Pdf &) = default;
    };
    struct Properties {
        std::vector<ViewProperty> rows;
        friend bool operator==(const Properties &, const Properties &) = default;
    };

    using Value = std::variant<Text, Html, Image, Pdf, Properties>;
    Value value = Text{};

    [[nodiscard]] static ViewerContent text(std::string value);
    [[nodiscard]] static ViewerContent html(std::string value);
    [[nodiscard]] static ViewerContent image(QByteArray data);
    [[nodiscard]] static ViewerContent pdf(QByteArray data);
    [[nodiscard]] static ViewerContent properties(std::vector<ViewProperty> rows);
    [[nodiscard]] ViewContent toWire() const;

    friend bool operator==(const ViewerContent &, const ViewerContent &) = default;
};

// Lister / Quick View plugin (WLX equivalent).
class ViewerPlugin {
  public:
    ViewerPlugin() = default;
    virtual ~ViewerPlugin() = default;
    ViewerPlugin(const ViewerPlugin &) = delete;
    ViewerPlugin &operator=(const ViewerPlugin &) = delete;
    ViewerPlugin(ViewerPlugin &&) = delete;
    ViewerPlugin &operator=(ViewerPlugin &&) = delete;

    // prefix contains up to the first 8 KiB of the file for header sniffing.
    virtual ViewerPriority priority(const std::string &filePath,
                                    const QByteArray &prefix,
                                    HostServices &services) = 0;

    // options is a bitmask of viewopt::* flags; services carries negotiated keep-alives & cancel.
    virtual ViewerContent render(const std::string &filePath,
                                 int options,
                                 HostServices &services) = 0;
};

} // namespace tc4::pluginsdk
