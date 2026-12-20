#pragma once

#include "tc4/pluginsdk/plugin_server.hpp"

#include <QByteArray>
#include <QJsonObject>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tc4::pluginsdk::detail {

using SteadyClock = std::chrono::steady_clock;

// Lock ordering (strictly cycle-free):
//   connectMutex_ -> (never nests any other lock)
//   handlesMutex_ -> laneMutex_ (reader only pushes tickets; never reversed)
//   inFlightMutex_ -> (leaf; copy state before calling request_stop)
//   heartbeatMutex_ -> (leaf; copy due states before calling sendAutoKeepAlive)
//   queueMutex_ -> (leaf)
//   RequestState::sendMutex -> ServerWriter::writeMutex_ (writeMutex_ is always innermost)
//   stderrMutex_ -> (leaf)
// Plugin virtual callbacks are NEVER invoked while holding any server lock.

class ShutdownPipe {
  public:
    ShutdownPipe();
    ~ShutdownPipe();
    ShutdownPipe(const ShutdownPipe &) = delete;
    ShutdownPipe &operator=(const ShutdownPipe &) = delete;
    ShutdownPipe(ShutdownPipe &&) = delete;
    ShutdownPipe &operator=(ShutdownPipe &&) = delete;

    [[nodiscard]] int readFd() const noexcept { return fds_[0]; }
    void signal() noexcept;

  private:
    int fds_[2]{-1, -1};
};

class ServerWriter {
  public:
    ServerWriter(int outFd, ShutdownPipe &shutdownPipe) noexcept;

    [[nodiscard]] bool sendRaw(const Response &response);
    [[nodiscard]] bool sendErrorDirect(int requestId, ErrorKind kind, std::string detail);
    [[nodiscard]] bool broken() const noexcept { return broken_.load(std::memory_order_acquire); }

  private:
    bool writeFully(const QByteArray &bytes);

    int outFd_;
    ShutdownPipe &shutdownPipe_;
    mutable std::mutex writeMutex_;
    std::atomic<bool> broken_{false};
};

enum class FinalizeResult : std::uint8_t {
    SentSuccess,
    CancelledInstead,
    SentError,
    AlreadyFinalized
};

enum class ChunkSendStatus : std::uint8_t {
    Sent,
    SuppressedOrBroken,
    FinalizedWithError
};

struct RequestState {
    int id = 0;
    std::uint64_t generation = 0;
    bool longSingleReply = false;
    int grantedServices = 0;
    std::chrono::milliseconds keepAliveInterval{0};
    std::chrono::milliseconds maxAutoKeepAlive{0};
    std::chrono::milliseconds minReportInterval{0};
    ServerWriter *writer = nullptr;

    std::stop_source stopSource;

    std::mutex sendMutex;
    bool finalized = false;
    bool hasReported = false;
    SteadyClock::time_point lastReportSent{};

    // Monotonic nanosecond timestamps for lock-free heartbeat scheduling updates.
    std::atomic<std::int64_t> lastPluginActivityNs{0};
    std::atomic<std::int64_t> nextAutoDeadlineNs{0};
    std::atomic<bool> autoKeepAliveArmed{false};
    std::atomic<bool> inHeartbeatScheduler{false};
    std::atomic<bool> finalizedAtomic{false};

    [[nodiscard]] bool keepAlivePermitted() const noexcept {
        return longSingleReply && ((grantedServices & hostsvc::singleReplyKeepAlive) != 0);
    }

    [[nodiscard]] ChunkSendStatus sendChunk(const QJsonObject &payload);
    [[nodiscard]] bool sendProgressKeepAlive(const Progress &progress, bool &needsHeartbeatRearm);
    [[nodiscard]] bool sendEmptyKeepAlive(bool isPluginOriginated, bool &needsHeartbeatRearm);
    void tryFireAutoKeepAlive(SteadyClock::time_point now);

    [[nodiscard]] FinalizeResult sendFinalPayload(const QJsonObject &payload);
    [[nodiscard]] FinalizeResult sendFinalEmpty();
    void sendFinalError(ErrorKind kind, std::string detail);

  private:
    [[nodiscard]] bool touchPluginActivity(SteadyClock::time_point now) noexcept;
};

class RequestHostServices final : public HostServices {
  public:
    RequestHostServices(std::shared_ptr<RequestState> state,
                        std::function<void(const std::shared_ptr<RequestState> &)> rearmHeartbeat);

    bool report(const Progress &progress) override;
    bool keepAlive() override;
    [[nodiscard]] int grantedServices() const noexcept override;
    [[nodiscard]] std::stop_token stopToken() const noexcept override;
    void log(const LogEvent &event) override;
    std::optional<std::string> request(const Prompt &prompt) override;
    std::optional<std::string> secret(const SecretOperation &operation) override;

  private:
    std::shared_ptr<RequestState> state_;
    std::function<void(const std::shared_ptr<RequestState> &)> rearmHeartbeat_;
};

struct HandleLane {
    std::mutex mutex;
    std::condition_variable_any cv;
    std::deque<std::uint64_t> pendingTickets;
    std::uint64_t nextTicket = 1;
};

struct ReadHandleEntry {
    std::shared_ptr<PluginReadStream> stream;
    std::shared_ptr<HandleLane> lane = std::make_shared<HandleLane>();
};

struct WriteHandleEntry {
    std::shared_ptr<PluginWriteStream> stream;
    std::shared_ptr<HandleLane> lane = std::make_shared<HandleLane>();
    bool poisoned = false;
    bool commitFailed = false;
};

struct HandleTicket {
    std::shared_ptr<HandleLane> lane;
    std::uint64_t ticket = 0;

    [[nodiscard]] bool valid() const noexcept { return lane != nullptr && ticket != 0; }
};

// RAII guard that guarantees a pre-assigned per-handle ticket is always removed
// from pendingTickets (whether executed, cancelled while queued/waiting, or throwing).
class TicketGuard {
  public:
    explicit TicketGuard(HandleTicket ticket) noexcept : ticket_(std::move(ticket)) {}
    ~TicketGuard();
    TicketGuard(const TicketGuard &) = delete;
    TicketGuard &operator=(const TicketGuard &) = delete;
    TicketGuard(TicketGuard &&) = delete;
    TicketGuard &operator=(TicketGuard &&) = delete;

    // Waits until this ticket is at pendingTickets.front(), waking immediately on stopToken.
    // Returns false if cancelled before reaching the front.
    [[nodiscard]] bool waitTurn(std::stop_token stopToken);
    void releaseNow() noexcept;

  private:
    HandleTicket ticket_;
    bool active_ = true;
};

struct QueuedTask {
    Request request;
    std::shared_ptr<RequestState> state;
    HandleTicket handleTicket;
};

enum class ConnectState : std::uint8_t { Idle, Connecting, Connected };

[[nodiscard]] bool isLongSingleReplyMethod(std::string_view methodName) noexcept;
[[nodiscard]] std::int64_t toNs(SteadyClock::time_point tp) noexcept;
[[nodiscard]] SteadyClock::time_point fromNs(std::int64_t ns) noexcept;

void safeCloseReadStream(const std::shared_ptr<PluginReadStream> &stream) noexcept;
void safeAbortWriteStream(const std::shared_ptr<PluginWriteStream> &stream) noexcept;

} // namespace tc4::pluginsdk::detail

namespace tc4::pluginsdk {

struct PluginServer::Impl {
    PluginServerConfig config;
    PluginServerOptions options;

    std::mutex helloMutex;
    HostHello hostHello{}; // defaults to legacy (services = 0) before hello

    // Active run-scoped state (initialized inside run(), cleaned up before run() returns).
    std::mutex inFlightMutex;
    std::unordered_map<int, std::shared_ptr<detail::RequestState>> inFlight;
    std::uint64_t nextGeneration = 1;

    std::mutex heartbeatMutex;
    std::condition_variable heartbeatCv;
    std::unordered_map<std::uint64_t, std::shared_ptr<detail::RequestState>> heartbeatEntries;
    bool heartbeatStop = false;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<detail::QueuedTask> taskQueue;
    std::size_t queuedBytes = 0;
    bool queueClosed = false;

    std::mutex connectMutex;
    std::condition_variable_any connectCv;
    detail::ConnectState fsConnectState = detail::ConnectState::Idle;

    std::mutex handlesMutex;
    std::unordered_map<std::int64_t, detail::ReadHandleEntry> readers;
    std::unordered_map<std::int64_t, detail::WriteHandleEntry> writers;
    std::int64_t nextHandle = 1;

    explicit Impl(PluginServerConfig cfg, PluginServerOptions opts);

    int run(ShellFds fds);

    [[nodiscard]] HostHello currentHostHello();
    void handleHello(const Request &request, detail::ServerWriter &writer);
    void handleCancel(const Request &request);
    void enqueueRequest(Request request, detail::ServerWriter &writer);

    [[nodiscard]] detail::HandleTicket reserveHandleTicket(const Request &request);
    void poisonWriterHandleIfWriteChunk(const Request &request);

    void registerHeartbeat(const std::shared_ptr<detail::RequestState> &state);
    void unregisterHeartbeat(std::uint64_t generation);
    void heartbeatLoop();

    void workerLoop();
    void executeTask(detail::QueuedTask &task);
    void dispatchRequest(const Request &request,
                         const std::shared_ptr<detail::RequestState> &state,
                         detail::RequestHostServices &services,
                         detail::TicketGuard &ticketGuard);

    // Category dispatchers
    void dispatchFileSystem(const Request &request,
                            const std::shared_ptr<detail::RequestState> &state,
                            detail::RequestHostServices &services,
                            detail::TicketGuard &ticketGuard);
    void dispatchArchiveEntries(const Request &request,
                                const std::shared_ptr<detail::RequestState> &state,
                                detail::RequestHostServices &services);
    void dispatchArchiveExtract(const Request &request,
                                const std::shared_ptr<detail::RequestState> &state,
                                detail::RequestHostServices &services);
    void dispatchArchivePack(const Request &request,
                             const std::shared_ptr<detail::RequestState> &state,
                             detail::RequestHostServices &services);
    void dispatchViewerPriority(const Request &request,
                                const std::shared_ptr<detail::RequestState> &state,
                                detail::RequestHostServices &services);
    void dispatchViewerRender(const Request &request,
                              const std::shared_ptr<detail::RequestState> &state,
                              detail::RequestHostServices &services);
    void dispatchContentFields(const Request &request,
                               const std::shared_ptr<detail::RequestState> &state);
    void dispatchContentValue(const Request &request,
                              const std::shared_ptr<detail::RequestState> &state,
                              detail::RequestHostServices &services);

    // FS helpers (implemented in plugin_server_fs.cpp)
    FileSystemPlugin &ensureFileSystemConnected(detail::RequestHostServices &services);
    void cleanUpFileSystemHandlesAndDisconnect() noexcept;
};

} // namespace tc4::pluginsdk
