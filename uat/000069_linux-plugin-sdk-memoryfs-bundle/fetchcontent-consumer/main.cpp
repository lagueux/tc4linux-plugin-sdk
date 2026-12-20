// Minimal external tc4linux plugin built only against the public tc4::pluginsdk target.
// fs.list "/" returns two fixed entries and logs one line to stderr (never stdout).

#include <tc4/pluginsdk/pluginsdk.hpp>

#include <memory>
#include <string>

namespace {
using namespace tc4::pluginsdk;

class UatFileSystem final : public FileSystemPlugin {
  public:
    void list(const std::string &path, const EntryBatchSink &sink, HostServices &services) override {
        services.log(LogEvent{.kind = LogEvent::Kind::Details, .message = "uat-stderr-only list " + path});
        if (path != "/") {
            throw PluginError(ErrorKind::NotFound, path);
        }
        static_cast<void>(sink({Entry{.name = "hello.txt", .isDirectory = false, .size = 5},
                                Entry{.name = "docs", .isDirectory = true}}));
    }

    Entry stat(const std::string &path, HostServices & /*services*/) override {
        if (path == "/hello.txt") {
            return Entry{.name = "hello.txt", .isDirectory = false, .size = 5};
        }
        throw PluginError(ErrorKind::NotFound, path);
    }

    std::unique_ptr<PluginReadStream>
    openRead(const std::string &path, std::uint64_t /*offset*/, HostServices & /*services*/) override {
        throw PluginError(ErrorKind::NotFound, path);
    }
};
} // namespace

int main() {
    PluginServer server(PluginServerConfig{
        .id = "com.example.uat.fetchcontent",
        .displayName = "UAT FetchContent consumer",
        .fileSystem = std::make_shared<UatFileSystem>(),
    });
    return server.run();
}
