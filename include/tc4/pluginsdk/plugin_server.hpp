#pragma once

#include "tc4/pluginsdk/content_provider.hpp"
#include "tc4/pluginsdk/file_system_plugin.hpp"
#include "tc4/pluginsdk/packer_plugin.hpp"
#include "tc4/pluginsdk/plugin_shell.hpp"
#include "tc4/pluginsdk/viewer_plugin.hpp"
#include "tc4/pluginsdk/wire.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>

namespace tc4::pluginsdk {

struct PluginServerConfig {
    std::string id;
    std::string displayName;
    std::shared_ptr<FileSystemPlugin> fileSystem = nullptr;
    std::shared_ptr<PackerPlugin> packer = nullptr;
    std::shared_ptr<ViewerPlugin> viewer = nullptr;
    std::shared_ptr<ContentProvider> content = nullptr;
};

struct PluginServerOptions {
    // Automatic empty keep-alive heartbeat interval on negotiated long single-reply calls.
    // Default 30 s (well below host's 180 s inactivity timeout; silent during short calls).
    // Set to 0 ms to disable automatic heartbeats (explicit services.report/keepAlive still work).
    std::chrono::milliseconds keepAliveInterval{std::chrono::seconds{30}};

    // Maximum duration of automatic heartbeats without plugin-originated report()/keepAlive()
    // activity. Once elapsed without plugin activity, automatic heartbeats stop for that request
    // so the host's 180 s inactivity timeout catches genuinely deadlocked plugins.
    // Set to 0 ms to disable automatic heartbeats.
    std::chrono::milliseconds maxAutoKeepAlive{std::chrono::minutes{10}};

    // Optional minimum interval between consecutive wire frames emitted by services.report()
    // (0 ms disables coalescing so every report() call emits directly when negotiated).
    std::chrono::milliseconds minReportInterval{0};

    // Worker pool thread count (0 = std::clamp(hardware_concurrency(), 4, 16)).
    std::size_t maxConcurrentRequests = 0;

    // Upper bound on simultaneously open FS read + write handles.
    std::size_t maxOpenHandles = 1024;

    // Upper bound on queued (not yet dispatched) request payload bytes (0 = unlimited).
    // One request is always accepted into an empty queue; overflow replies ErrorKind::Failed
    // immediately without blocking the reader thread or inline method::cancel handling.
    std::size_t maxQueuedBytes = kMaxFrameLength;
};

// High-level out-of-process SDK 2 server runtime: owns length-prefixed JSON framing,
// hello/HostHello negotiation, concurrent worker dispatch, inline method::cancel -> stop_token,
// bounded automatic keep-alive heartbeats, per-handle FIFO FS open-handle management,
// broken-pipe wakeup, and clean drain/cleanup on pipe EOF.
class PluginServer {
  public:
    explicit PluginServer(PluginServerConfig config, PluginServerOptions options = {});
    ~PluginServer();
    PluginServer(const PluginServer &) = delete;
    PluginServer &operator=(const PluginServer &) = delete;
    PluginServer(PluginServer &&) noexcept;
    PluginServer &operator=(PluginServer &&) noexcept;

    // Runs until clean EOF (returns 0) or fatal framing / broken stdout error (returns 1).
    int run(ShellFds fds = {});

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tc4::pluginsdk
