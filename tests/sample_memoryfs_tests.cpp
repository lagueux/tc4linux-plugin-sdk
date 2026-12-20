#include "pipe_test_client.hpp"
#include "tc4/pluginsdk/manifest.hpp"
#include "tc4/pluginsdk/payloads.hpp"
#include "tc4/pluginsdk/wire.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QFile>

#include <filesystem>
#include <string>

#ifdef TC4_SAMPLE_MEMORYFS_BUNDLE_DIR

namespace {
using namespace tc4::pluginsdk;
using namespace tc4::pluginsdk::testutil;
namespace fs = std::filesystem;

fs::path bundleDir() {
    return fs::path(TC4_SAMPLE_MEMORYFS_BUNDLE_DIR);
}

fs::path sampleExecutable() {
    return bundleDir() / "Contents" / "Linux" / "SamplePluginMemoryFS";
}
} // namespace

TEST_CASE("MemoryFS.tc4lplugin bundle follows universal Linux layout with zero symlinks",
          "[pluginsdk][sample][bundle]") {
    const fs::path root = bundleDir();
    REQUIRE(fs::is_directory(root));
    REQUIRE_FALSE(fs::is_symlink(root));

    // Walk entire bundle: regular files and directories only, zero symlinks.
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        CHECK_FALSE(entry.is_symlink());
        CHECK((entry.is_directory() || entry.is_regular_file()));
    }

    const fs::path manifestPath = root / "Contents" / "Resources" / "manifest.json";
    REQUIRE(fs::is_regular_file(manifestPath));
    QFile file(QString::fromStdString(manifestPath.string()));
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto parsed = parseManifest(file.readAll());
    REQUIRE(parsed.has_value());
    CHECK(parsed->id == "com.tc4linux.sample.memoryfs");
    CHECK(parsed->executable == std::optional<std::string>("SamplePluginMemoryFS"));
    CHECK(parsed->types == std::vector<PluginType>{PluginType::FileSystem, PluginType::Content});

    const fs::path exePath = sampleExecutable();
    REQUIRE(fs::is_regular_file(exePath));
    const auto perms = fs::status(exePath).permissions();
    CHECK((perms & fs::perms::owner_exec) != fs::perms::none);
}

TEST_CASE("SamplePluginMemoryFS serves FS and content requests over real pipes",
          "[pluginsdk][sample]") {
    PipeTestClient client;
    client.launchProcess(sampleExecutable().string());

    const Hello hello = client.sendHello();
    CHECK(hello.id == "com.tc4linux.sample.memoryfs");
    CHECK(hello.sdkVersion == kSdkVersion);
    CHECK(hello.fileSystemCapabilities ==
          std::optional<int>(fscap::write | fscap::remove | fscap::makeDirectory | fscap::rename |
                             fscap::resume));

    // Read /readme.txt via short 16-byte pull chunks.
    client.sendRequest(2, method::openRead, OpenRead{.path = "/readme.txt", .offset = 0});
    const auto handle = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(handle.has_value());

    QByteArray data;
    int chunkCount = 0;
    int reqId = 3;
    for (;;) {
        client.sendRequest(
            reqId++, method::readChunk, ReadChunk{.handle = handle->handle, .maxBytes = 64});
        const auto chunk = decodePayload<Chunk>(*client.readResponse()->payload);
        REQUIRE(chunk.has_value());
        if (chunk->data.isEmpty()) {
            break;
        }
        ++chunkCount;
        data.append(chunk->data);
    }
    CHECK(chunkCount >= 2);
    CHECK(data == "This file lives inside a plugin, not on disk.\n");
    client.sendRequest(reqId++, method::closeRead, *handle);
    CHECK_FALSE(client.readResponse()->error.has_value());

    // Staged write + probe + rename + delete.
    client.sendRequest(reqId++, method::openWrite, OpenWrite{.path = "/uploaded.txt"});
    const auto wh = decodePayload<Handle>(*client.readResponse()->payload);
    REQUIRE(wh.has_value());
    client.sendRequest(
        reqId++, method::writeChunk, WriteChunk{.handle = wh->handle, .data = "abc123"});
    CHECK_FALSE(client.readResponse()->error.has_value());
    client.sendRequest(reqId++, method::commitWrite, *wh);
    CHECK_FALSE(client.readResponse()->error.has_value());

    client.sendRequest(reqId++, method::probe, Path{.path = "/uploaded.txt"});
    const auto probe = decodePayload<DestinationState>(*client.readResponse()->payload);
    REQUIRE(probe.has_value());
    CHECK(probe->state == "resumable");
    CHECK(probe->offset == std::optional<std::uint64_t>(6));

    // Content provider: value, blank, and error.
    client.sendRequest(
        reqId++, method::contentValue, FieldRequest{.field = "memoryfs.name", .path = "/a/demo.txt"});
    const auto val = decodePayload<FieldValueDTO>(*client.readResponse()->payload);
    REQUIRE(val.has_value());
    CHECK(val->value == FieldValue(Text{.value = "demo.txt"}));

    client.sendRequest(
        reqId++, method::contentValue, FieldRequest{.field = "memoryfs.name", .path = "/a/blank"});
    const auto blank = client.readResponse();
    REQUIRE(blank.has_value());
    CHECK_FALSE(blank->error.has_value());
    CHECK_FALSE(blank->payload.has_value());

    client.sendRequest(
        reqId++, method::contentValue, FieldRequest{.field = "memoryfs.name", .path = "/a/fails"});
    const auto fail = client.readResponse();
    REQUIRE(fail.has_value());
    REQUIRE(fail->error.has_value());
    CHECK(fail->error->kind == ErrorKind::Failed);

    CHECK(client.finish() == 0);
}

TEST_CASE("SamplePluginMemoryFS gates keep-alives on host bit 1 and honours cancel on /slow.bin",
          "[pluginsdk][sample][keepalive][cancel]") {
    for (const int mask : {hostsvc::singleReplyKeepAlive, 0}) {
        PipeTestClient client;
        client.launchProcess(sampleExecutable().string());
        static_cast<void>(client.sendHello(mask));

        client.sendRequest(2, method::openRead, OpenRead{.path = "/slow.bin"});
        const auto replies = client.readAllFor(2);
        REQUIRE_FALSE(replies.empty());
        CHECK(replies.back().isFinal);
        CHECK_FALSE(replies.back().error.has_value());
        const std::size_t keepAlives = replies.size() - 1;
        if (mask == 0) {
            CHECK(keepAlives == 0U);
        } else {
            CHECK(keepAlives == 20U);
            const auto first = decodePayload<WireProgress>(*replies.front().payload);
            REQUIRE(first.has_value());
            CHECK(first->source == std::optional<std::string>("/slow.bin"));
        }
        CHECK(client.finish() == 0);
    }

    // Host cancel stops /slow.bin early and keeps the child process healthy for follow-up stat.
    PipeTestClient client;
    client.launchProcess(sampleExecutable().string());
    static_cast<void>(
        client.sendHello(hostsvc::singleReplyKeepAlive | hostsvc::requestCancellation));

    client.sendRequest(2, method::openRead, OpenRead{.path = "/slow.bin"});
    const auto firstKeepAlive = client.readResponse();
    REQUIRE(firstKeepAlive.has_value());
    CHECK(firstKeepAlive->id == 2);
    CHECK_FALSE(firstKeepAlive->isFinal);

    client.sendRequest(3, method::cancel, Cancel{.id = 2});
    const auto rest = client.readAllFor(2);
    REQUIRE_FALSE(rest.empty());
    CHECK(rest.back().isFinal);
    REQUIRE(rest.back().error.has_value());
    CHECK(rest.back().error->kind == ErrorKind::Cancelled);
    CHECK(rest.size() <= 3U);

    client.sendRequest(4, method::stat, Path{.path = "/readme.txt"});
    const auto statReply = client.readResponse();
    REQUIRE(statReply.has_value());
    CHECK(statReply->id == 4);
    CHECK_FALSE(statReply->error.has_value());

    CHECK(client.finish() == 0);
}

#endif
