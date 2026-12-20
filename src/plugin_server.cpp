#include "plugin_server_internal.hpp"

#include <QJsonDocument>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <exception>
#include <iterator>
#include <limits>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace tc4::pluginsdk::detail {
namespace {

constexpr std::size_t kArchiveBatchSize = 256;
constexpr std::size_t kMinDefaultWorkers = 4;
constexpr std::size_t kMaxDefaultWorkers = 16;

enum class ReadStatus : std::uint8_t { Ok, CleanEof, Shutdown, Error };

std::mutex &stderrLock() {
    static std::mutex lock;
    return lock;
}

const char *logKindName(LogEvent::Kind kind) noexcept {
    switch (kind) {
    case LogEvent::Kind::Connect:
        return "connect";
    case LogEvent::Kind::Disconnect:
        return "disconnect";
    case LogEvent::Kind::Details:
        return "details";
    case LogEvent::Kind::TransferComplete:
        return "transfer-complete";
    case LogEvent::Kind::OperationComplete:
        return "operation-complete";
    case LogEvent::Kind::ImportantError:
        return "error";
    }
    return "details";
}

ReadStatus readExact(int inFd,
                     int shutdownReadFd,
                     QByteArray &buffer,
                     std::size_t count,
                     bool allowCleanEof) {
    buffer.resize(static_cast<qsizetype>(count));
    std::size_t got = 0;
    while (got < count) {
        std::array<pollfd, 2> fds{{{.fd = inFd, .events = POLLIN, .revents = 0},
                                   {.fd = shutdownReadFd, .events = POLLIN, .revents = 0}}};
        const int ready = ::poll(fds.data(), fds.size(), -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return ReadStatus::Error;
        }
        if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            return ReadStatus::Shutdown;
        }
        if ((fds[0].revents & (POLLERR | POLLNVAL)) != 0 && (fds[0].revents & POLLIN) == 0) {
            return ReadStatus::Error;
        }
        // POLLHUP | POLLIN drains any buffered bytes until ::read returns 0.
        const ssize_t n = ::read(
            inFd, std::next(buffer.data(), static_cast<std::ptrdiff_t>(got)), count - got);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return ReadStatus::Error;
        }
        if (n == 0) {
            return (allowCleanEof && got == 0) ? ReadStatus::CleanEof : ReadStatus::Error;
        }
        got += static_cast<std::size_t>(n);
    }
    return ReadStatus::Ok;
}

template <typename T> T decodeOrThrow(const Request &request, const char *label) {
    const auto decoded = decodePayload<T>(request.payload);
    if (!decoded) {
        throw PluginError(ErrorKind::Failed, std::string("invalid ") + label + " payload");
    }
    return *decoded;
}

} // namespace

ShutdownPipe::ShutdownPipe() {
    if (::pipe2(fds_, O_CLOEXEC | O_NONBLOCK) != 0) {
        fds_[0] = -1;
        fds_[1] = -1;
    }
}

ShutdownPipe::~ShutdownPipe() {
    if (fds_[0] >= 0) {
        ::close(fds_[0]);
    }
    if (fds_[1] >= 0) {
        ::close(fds_[1]);
    }
}

void ShutdownPipe::signal() noexcept {
    if (fds_[1] < 0) {
        return;
    }
    const char byte = 1;
    for (;;) {
        const ssize_t n = ::write(fds_[1], &byte, 1);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        // EAGAIN / EWOULDBLOCK means the pipe is already signaled.
        break;
    }
}

ServerWriter::ServerWriter(int outFd, ShutdownPipe &shutdownPipe) noexcept
    : outFd_(outFd), shutdownPipe_(shutdownPipe) {}

bool ServerWriter::sendRaw(const Response &response) {
    const QByteArray framed = checkedFrame(encode(response));
    return writeFully(framed);
}

bool ServerWriter::sendErrorDirect(int requestId, ErrorKind kind, std::string detail) {
    try {
        return sendRaw(Response{.id = requestId,
                                .payload = std::nullopt,
                                .error = ErrorPayload{.kind = kind, .detail = std::move(detail)},
                                .isFinal = true});
    } catch (const std::exception &) {
        return false;
    }
}

bool ServerWriter::writeFully(const QByteArray &bytes) {
    const std::scoped_lock guard(writeMutex_);
    if (broken_.load(std::memory_order_relaxed)) {
        return false;
    }
    std::size_t done = 0;
    const auto total = static_cast<std::size_t>(bytes.size());
    while (done < total) {
        const ssize_t n = ::write(
            outFd_, std::next(bytes.constData(), static_cast<std::ptrdiff_t>(done)), total - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            broken_.store(true, std::memory_order_release);
            shutdownPipe_.signal();
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

bool isLongSingleReplyMethod(std::string_view methodName) noexcept {
    return methodName == method::openRead || methodName == method::readChunk ||
           methodName == method::writeChunk || methodName == method::commitWrite ||
           methodName == method::remove || methodName == method::rename ||
           methodName == method::archiveExtract || methodName == method::archivePack ||
           methodName == method::viewerRender;
}

std::int64_t toNs(SteadyClock::time_point tp) noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count();
}

SteadyClock::time_point fromNs(std::int64_t ns) noexcept {
    return SteadyClock::time_point(std::chrono::nanoseconds(ns));
}

void safeCloseReadStream(const std::shared_ptr<PluginReadStream> &stream) noexcept {
    if (!stream) {
        return;
    }
    try {
        stream->close();
    } catch (...) {
    }
}

void safeAbortWriteStream(const std::shared_ptr<PluginWriteStream> &stream) noexcept {
    if (!stream) {
        return;
    }
    try {
        stream->abort();
    } catch (...) {
    }
}

bool RequestState::touchPluginActivity(SteadyClock::time_point now) noexcept {
    lastPluginActivityNs.store(toNs(now), std::memory_order_release);
    if (keepAliveInterval.count() > 0 && maxAutoKeepAlive.count() > 0 && keepAlivePermitted()) {
        nextAutoDeadlineNs.store(toNs(now + keepAliveInterval), std::memory_order_release);
        const bool wasArmed = autoKeepAliveArmed.exchange(true, std::memory_order_acq_rel);
        return !wasArmed || !inHeartbeatScheduler.load(std::memory_order_acquire);
    }
    return false;
}

ChunkSendStatus RequestState::sendChunk(const QJsonObject &payload) {
    const std::scoped_lock guard(sendMutex);
    if (finalized || stopSource.stop_requested()) {
        return ChunkSendStatus::SuppressedOrBroken;
    }
    const Response response{.id = id,
                            .payload = QJsonDocument(payload).toJson(QJsonDocument::Compact),
                            .error = std::nullopt,
                            .isFinal = false};
    try {
        if (!writer->sendRaw(response)) {
            return ChunkSendStatus::SuppressedOrBroken;
        }
        return stopSource.stop_requested() ? ChunkSendStatus::SuppressedOrBroken
                                           : ChunkSendStatus::Sent;
    } catch (const PluginError &error) {
        finalized = true;
        finalizedAtomic.store(true, std::memory_order_release);
        autoKeepAliveArmed.store(false, std::memory_order_release);
        static_cast<void>(writer->sendErrorDirect(id, error.kind(), error.detail()));
        return ChunkSendStatus::FinalizedWithError;
    } catch (const std::exception &error) {
        finalized = true;
        finalizedAtomic.store(true, std::memory_order_release);
        autoKeepAliveArmed.store(false, std::memory_order_release);
        static_cast<void>(writer->sendErrorDirect(id, ErrorKind::Failed, error.what()));
        return ChunkSendStatus::FinalizedWithError;
    }
}

bool RequestState::sendProgressKeepAlive(const Progress &progress, bool &needsHeartbeatRearm) {
    needsHeartbeatRearm = false;
    const std::scoped_lock guard(sendMutex);
    if (finalized || stopSource.stop_requested()) {
        return false;
    }
    const auto now = SteadyClock::now();
    needsHeartbeatRearm = touchPluginActivity(now);
    if (!keepAlivePermitted()) {
        return !stopSource.stop_requested() && !writer->broken();
    }
    // Optional report throttling: always emit the first report and 100% completion.
    if (minReportInterval.count() > 0 && hasReported && progress.percent != std::optional<int>(100) &&
        (now - lastReportSent) < minReportInterval) {
        return !stopSource.stop_requested() && !writer->broken();
    }
    const WireProgress wireProgress{.source = progress.source,
                                    .destination = progress.destination,
                                    .bytesTransferred = progress.bytesTransferred,
                                    .totalBytes = progress.totalBytes,
                                    .percent = progress.percent};
    const Response response{.id = id,
                            .payload = encodePayload(wireProgress),
                            .error = std::nullopt,
                            .isFinal = false};
    try {
        const bool ok = writer->sendRaw(response);
        if (ok) {
            hasReported = true;
            lastReportSent = now;
        }
        return ok && !stopSource.stop_requested();
    } catch (const std::exception &) {
        return false;
    }
}

bool RequestState::sendEmptyKeepAlive(bool isPluginOriginated, bool &needsHeartbeatRearm) {
    needsHeartbeatRearm = false;
    const std::scoped_lock guard(sendMutex);
    if (finalized || stopSource.stop_requested()) {
        return false;
    }
    const auto now = SteadyClock::now();
    if (isPluginOriginated) {
        needsHeartbeatRearm = touchPluginActivity(now);
    }
    if (!keepAlivePermitted()) {
        return !stopSource.stop_requested() && !writer->broken();
    }
    const Response response{
        .id = id, .payload = std::nullopt, .error = std::nullopt, .isFinal = false};
    try {
        return writer->sendRaw(response) && !stopSource.stop_requested();
    } catch (const std::exception &) {
        return false;
    }
}

void RequestState::tryFireAutoKeepAlive(SteadyClock::time_point now) {
    const std::scoped_lock guard(sendMutex);
    if (finalized || stopSource.stop_requested() || !autoKeepAliveArmed.load(std::memory_order_acquire) ||
        !keepAlivePermitted()) {
        autoKeepAliveArmed.store(false, std::memory_order_release);
        return;
    }
    const auto nextDeadline = fromNs(nextAutoDeadlineNs.load(std::memory_order_acquire));
    if (now < nextDeadline) {
        return;
    }
    const auto lastActivity = fromNs(lastPluginActivityNs.load(std::memory_order_acquire));
    if ((now - lastActivity) >= maxAutoKeepAlive) {
        // Auto keep-alive budget exhausted without plugin activity: disarm so the host's
        // 180 s inactivity timeout re-engages on genuinely deadlocked plugins.
        autoKeepAliveArmed.store(false, std::memory_order_release);
        return;
    }
    const Response response{
        .id = id, .payload = std::nullopt, .error = std::nullopt, .isFinal = false};
    try {
        if (!writer->sendRaw(response)) {
            autoKeepAliveArmed.store(false, std::memory_order_release);
            return;
        }
    } catch (const std::exception &) {
        autoKeepAliveArmed.store(false, std::memory_order_release);
        return;
    }
    nextAutoDeadlineNs.store(toNs(now + keepAliveInterval), std::memory_order_release);
}

FinalizeResult RequestState::sendFinalPayload(const QJsonObject &payload) {
    const std::scoped_lock guard(sendMutex);
    if (finalized) {
        return FinalizeResult::AlreadyFinalized;
    }
    finalized = true;
    finalizedAtomic.store(true, std::memory_order_release);
    autoKeepAliveArmed.store(false, std::memory_order_release);
    if (stopSource.stop_requested()) {
        static_cast<void>(writer->sendErrorDirect(id, ErrorKind::Cancelled, {}));
        return FinalizeResult::CancelledInstead;
    }
    const Response response{.id = id,
                            .payload = QJsonDocument(payload).toJson(QJsonDocument::Compact),
                            .error = std::nullopt,
                            .isFinal = true};
    try {
        return writer->sendRaw(response) ? FinalizeResult::SentSuccess : FinalizeResult::SentError;
    } catch (const PluginError &error) {
        static_cast<void>(writer->sendErrorDirect(id, error.kind(), error.detail()));
        return FinalizeResult::SentError;
    } catch (const std::exception &error) {
        static_cast<void>(writer->sendErrorDirect(id, ErrorKind::Failed, error.what()));
        return FinalizeResult::SentError;
    }
}

FinalizeResult RequestState::sendFinalEmpty() {
    const std::scoped_lock guard(sendMutex);
    if (finalized) {
        return FinalizeResult::AlreadyFinalized;
    }
    finalized = true;
    finalizedAtomic.store(true, std::memory_order_release);
    autoKeepAliveArmed.store(false, std::memory_order_release);
    if (stopSource.stop_requested()) {
        static_cast<void>(writer->sendErrorDirect(id, ErrorKind::Cancelled, {}));
        return FinalizeResult::CancelledInstead;
    }
    const Response response{
        .id = id, .payload = std::nullopt, .error = std::nullopt, .isFinal = true};
    try {
        return writer->sendRaw(response) ? FinalizeResult::SentSuccess : FinalizeResult::SentError;
    } catch (const PluginError &error) {
        static_cast<void>(writer->sendErrorDirect(id, error.kind(), error.detail()));
        return FinalizeResult::SentError;
    } catch (const std::exception &error) {
        static_cast<void>(writer->sendErrorDirect(id, ErrorKind::Failed, error.what()));
        return FinalizeResult::SentError;
    }
}

void RequestState::sendFinalError(ErrorKind kind, std::string detail) {
    const std::scoped_lock guard(sendMutex);
    if (finalized) {
        return;
    }
    finalized = true;
    finalizedAtomic.store(true, std::memory_order_release);
    autoKeepAliveArmed.store(false, std::memory_order_release);
    static_cast<void>(writer->sendErrorDirect(id, kind, std::move(detail)));
}

RequestHostServices::RequestHostServices(
    std::shared_ptr<RequestState> state,
    std::function<void(const std::shared_ptr<RequestState> &)> rearmHeartbeat)
    : state_(std::move(state)), rearmHeartbeat_(std::move(rearmHeartbeat)) {}

bool RequestHostServices::report(const Progress &progress) {
    bool needsRearm = false;
    const bool ok = state_->sendProgressKeepAlive(progress, needsRearm);
    if (ok && needsRearm && rearmHeartbeat_) {
        rearmHeartbeat_(state_);
    }
    return ok;
}

bool RequestHostServices::keepAlive() {
    bool needsRearm = false;
    const bool ok = state_->sendEmptyKeepAlive(/*isPluginOriginated=*/true, needsRearm);
    if (ok && needsRearm && rearmHeartbeat_) {
        rearmHeartbeat_(state_);
    }
    return ok;
}

int RequestHostServices::grantedServices() const noexcept {
    return state_->grantedServices;
}

std::stop_token RequestHostServices::stopToken() const noexcept {
    return state_->stopSource.get_token();
}

void RequestHostServices::log(const LogEvent &event) {
    const std::scoped_lock guard(stderrLock());
    static_cast<void>(
        std::fprintf(stderr, "[tc4-plugin:%s] %s\n", logKindName(event.kind), event.message.c_str()));
    static_cast<void>(std::fflush(stderr));
}

std::optional<std::string> RequestHostServices::request(const Prompt & /*prompt*/) {
    return std::nullopt;
}

std::optional<std::string> RequestHostServices::secret(const SecretOperation & /*operation*/) {
    return std::nullopt;
}

TicketGuard::~TicketGuard() {
    releaseNow();
}

bool TicketGuard::waitTurn(std::stop_token stopToken) {
    if (!active_ || !ticket_.valid()) {
        return !stopToken.stop_requested();
    }
    std::unique_lock lock(ticket_.lane->mutex);
    const bool ready = ticket_.lane->cv.wait(lock, stopToken, [&] {
        return !ticket_.lane->pendingTickets.empty() &&
               ticket_.lane->pendingTickets.front() == ticket_.ticket;
    });
    return ready;
}

void TicketGuard::releaseNow() noexcept {
    if (!active_ || !ticket_.valid()) {
        active_ = false;
        return;
    }
    active_ = false;
    {
        const std::scoped_lock lock(ticket_.lane->mutex);
        auto &pending = ticket_.lane->pendingTickets;
        const auto found = std::find(pending.begin(), pending.end(), ticket_.ticket);
        if (found != pending.end()) {
            pending.erase(found);
        }
    }
    ticket_.lane->cv.notify_all();
}

} // namespace tc4::pluginsdk::detail

namespace tc4::pluginsdk {

PluginServer::Impl::Impl(PluginServerConfig cfg, PluginServerOptions opts)
    : config(std::move(cfg)), options(opts) {}

HostHello PluginServer::Impl::currentHostHello() {
    const std::scoped_lock lock(helloMutex);
    return hostHello;
}

void PluginServer::Impl::handleHello(const Request &request, detail::ServerWriter &writer) {
    HostHello decoded{};
    if (!request.payload.isEmpty()) {
        const auto parsed = decodePayload<HostHello>(request.payload);
        if (!parsed) {
            static_cast<void>(
                writer.sendErrorDirect(request.id, ErrorKind::Failed, "invalid hello payload"));
            return;
        }
        decoded = *parsed;
    }
    {
        const std::scoped_lock lock(helloMutex);
        hostHello = decoded;
    }
    Hello reply;
    reply.id = config.id;
    reply.displayName = config.displayName;
    reply.sdkVersion = kSdkVersion;
    if (config.fileSystem) {
        reply.fileSystemCapabilities = fileSystemCapabilitiesOf(*config.fileSystem);
    }
    if (config.packer) {
        reply.packerCapabilities = packerCapabilitiesOf(*config.packer);
        reply.packerExtensions = config.packer->extensions();
    }
    const Response response{.id = request.id,
                            .payload = encodePayload(reply),
                            .error = std::nullopt,
                            .isFinal = true};
    try {
        static_cast<void>(writer.sendRaw(response));
    } catch (const PluginError &error) {
        static_cast<void>(writer.sendErrorDirect(request.id, error.kind(), error.detail()));
    } catch (const std::exception &error) {
        static_cast<void>(writer.sendErrorDirect(request.id, ErrorKind::Failed, error.what()));
    }
}

void PluginServer::Impl::handleCancel(const Request &request) {
    // Malformed cancel payloads are silently ignored (never close the connection).
    const auto cancel = decodePayload<Cancel>(request.payload);
    if (!cancel) {
        return;
    }
    std::shared_ptr<detail::RequestState> target;
    {
        const std::scoped_lock lock(inFlightMutex);
        if (const auto found = inFlight.find(cancel->id); found != inFlight.end()) {
            target = found->second;
        }
    }
    if (target) {
        target->stopSource.request_stop();
    }
}

void PluginServer::Impl::registerHeartbeat(const std::shared_ptr<detail::RequestState> &state) {
    if (!state->autoKeepAliveArmed.load(std::memory_order_acquire) ||
        state->finalizedAtomic.load(std::memory_order_acquire) ||
        state->stopSource.stop_requested()) {
        return;
    }
    {
        const std::scoped_lock lock(heartbeatMutex);
        if (heartbeatStop || state->finalizedAtomic.load(std::memory_order_acquire) ||
            !state->autoKeepAliveArmed.load(std::memory_order_acquire) ||
            state->stopSource.stop_requested()) {
            return;
        }
        state->inHeartbeatScheduler.store(true, std::memory_order_release);
        heartbeatEntries[state->generation] = state;
    }
    heartbeatCv.notify_one();
}

void PluginServer::Impl::unregisterHeartbeat(std::uint64_t generation) {
    const std::scoped_lock lock(heartbeatMutex);
    if (const auto found = heartbeatEntries.find(generation); found != heartbeatEntries.end()) {
        found->second->inHeartbeatScheduler.store(false, std::memory_order_release);
        heartbeatEntries.erase(found);
    }
}

void PluginServer::Impl::heartbeatLoop() {
    for (;;) {
        std::vector<std::shared_ptr<detail::RequestState>> due;
        {
            std::unique_lock lock(heartbeatMutex);
            if (heartbeatStop) {
                return;
            }
            const auto now = detail::SteadyClock::now();
            std::optional<detail::SteadyClock::time_point> earliest;
            for (auto it = heartbeatEntries.begin(); it != heartbeatEntries.end();) {
                const auto &entry = it->second;
                if (!entry->autoKeepAliveArmed.load(std::memory_order_acquire) ||
                    entry->finalizedAtomic.load(std::memory_order_acquire) ||
                    entry->stopSource.stop_requested()) {
                    entry->inHeartbeatScheduler.store(false, std::memory_order_release);
                    it = heartbeatEntries.erase(it);
                    continue;
                }
                const auto deadline =
                    detail::fromNs(entry->nextAutoDeadlineNs.load(std::memory_order_acquire));
                if (deadline <= now) {
                    due.push_back(entry);
                } else if (!earliest || deadline < *earliest) {
                    earliest = deadline;
                }
                ++it;
            }
            if (due.empty()) {
                if (earliest) {
                    heartbeatCv.wait_until(lock, *earliest);
                } else {
                    heartbeatCv.wait(lock);
                }
                continue;
            }
        }
        const auto fireNow = detail::SteadyClock::now();
        for (const auto &state : due) {
            state->tryFireAutoKeepAlive(fireNow);
        }
    }
}

void PluginServer::Impl::enqueueRequest(Request request, detail::ServerWriter &writer) {
    const auto payloadBytes = static_cast<std::size_t>(request.payload.size());
    bool queueFull = false;
    {
        const std::scoped_lock lock(queueMutex);
        // Check queue byte cap BEFORE assigning any per-handle FIFO ticket so rejected
        // requests never occupy pendingTickets or block inline method::cancel handling.
        if (options.maxQueuedBytes > 0 && !taskQueue.empty() &&
            (queuedBytes + payloadBytes) > options.maxQueuedBytes) {
            queueFull = true;
        }
    }
    if (queueFull) {
        poisonWriterHandleIfWriteChunk(request);
        static_cast<void>(
            writer.sendErrorDirect(request.id, ErrorKind::Failed, "plugin request queue full"));
        return;
    }

    const HostHello hello = currentHostHello();
    auto state = std::make_shared<detail::RequestState>();
    state->id = request.id;
    state->longSingleReply = detail::isLongSingleReplyMethod(request.method);
    state->grantedServices = hello.services;
    state->keepAliveInterval = options.keepAliveInterval;
    state->maxAutoKeepAlive = options.maxAutoKeepAlive;
    state->minReportInterval = options.minReportInterval;
    state->writer = &writer;

    const auto now = detail::SteadyClock::now();
    state->lastPluginActivityNs.store(detail::toNs(now), std::memory_order_release);
    if (state->keepAlivePermitted() && options.keepAliveInterval.count() > 0 &&
        options.maxAutoKeepAlive.count() > 0) {
        state->nextAutoDeadlineNs.store(detail::toNs(now + options.keepAliveInterval),
                                        std::memory_order_release);
        state->autoKeepAliveArmed.store(true, std::memory_order_release);
    }

    {
        const std::scoped_lock lock(inFlightMutex);
        state->generation = nextGeneration++;
        inFlight[request.id] = state;
    }

    detail::HandleTicket ticket = reserveHandleTicket(request);
    registerHeartbeat(state);

    {
        const std::scoped_lock lock(queueMutex);
        queuedBytes += payloadBytes;
        taskQueue.push_back(detail::QueuedTask{.request = std::move(request),
                                               .state = std::move(state),
                                               .handleTicket = std::move(ticket)});
    }
    queueCv.notify_one();
}

void PluginServer::Impl::workerLoop() {
    for (;;) {
        detail::QueuedTask task;
        {
            std::unique_lock lock(queueMutex);
            queueCv.wait(lock, [&] { return queueClosed || !taskQueue.empty(); });
            if (taskQueue.empty()) {
                return;
            }
            task = std::move(taskQueue.front());
            taskQueue.pop_front();
            const auto payloadBytes = static_cast<std::size_t>(task.request.payload.size());
            queuedBytes = queuedBytes >= payloadBytes ? (queuedBytes - payloadBytes) : 0;
        }
        executeTask(task);
    }
}

void PluginServer::Impl::executeTask(detail::QueuedTask &task) {
    detail::TicketGuard ticketGuard(std::move(task.handleTicket));
    const auto cleanup = [&] {
        ticketGuard.releaseNow();
        unregisterHeartbeat(task.state->generation);
        const std::scoped_lock lock(inFlightMutex);
        if (const auto found = inFlight.find(task.request.id);
            found != inFlight.end() && found->second->generation == task.state->generation) {
            inFlight.erase(found);
        }
    };

    try {
        detail::RequestHostServices services(
            task.state,
            [this](const std::shared_ptr<detail::RequestState> &state) {
                registerHeartbeat(state);
            });
        // Cancel while still queued: skip plugin callback, release ticket via RAII guard.
        if (services.isCancelled()) {
            task.state->sendFinalError(ErrorKind::Cancelled, {});
            cleanup();
            return;
        }
        dispatchRequest(task.request, task.state, services, ticketGuard);
    } catch (const PluginError &error) {
        task.state->sendFinalError(error.kind(), error.detail());
    } catch (const std::exception &error) {
        if (task.state->stopSource.stop_requested()) {
            task.state->sendFinalError(ErrorKind::Cancelled, {});
        } else {
            task.state->sendFinalError(ErrorKind::Failed, error.what());
        }
    } catch (...) {
        if (task.state->stopSource.stop_requested()) {
            task.state->sendFinalError(ErrorKind::Cancelled, {});
        } else {
            task.state->sendFinalError(ErrorKind::Failed, "unknown plugin exception");
        }
    }
    cleanup();
}

void PluginServer::Impl::dispatchRequest(const Request &request,
                                         const std::shared_ptr<detail::RequestState> &state,
                                         detail::RequestHostServices &services,
                                         detail::TicketGuard &ticketGuard) {
    if (request.method == method::list || request.method == method::stat ||
        request.method == method::openRead || request.method == method::readChunk ||
        request.method == method::closeRead || request.method == method::openWrite ||
        request.method == method::writeChunk || request.method == method::commitWrite ||
        request.method == method::abortWrite || request.method == method::makeDirectory ||
        request.method == method::remove || request.method == method::rename ||
        request.method == method::probe) {
        dispatchFileSystem(request, state, services, ticketGuard);
    } else if (request.method == method::archiveEntries) {
        dispatchArchiveEntries(request, state, services);
    } else if (request.method == method::archiveExtract) {
        dispatchArchiveExtract(request, state, services);
    } else if (request.method == method::archivePack) {
        dispatchArchivePack(request, state, services);
    } else if (request.method == method::viewerPriority) {
        dispatchViewerPriority(request, state, services);
    } else if (request.method == method::viewerRender) {
        dispatchViewerRender(request, state, services);
    } else if (request.method == method::contentFields) {
        dispatchContentFields(request, state);
    } else if (request.method == method::contentValue) {
        dispatchContentValue(request, state, services);
    } else {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
}

void PluginServer::Impl::dispatchArchiveEntries(
    const Request &request,
    const std::shared_ptr<detail::RequestState> &state,
    detail::RequestHostServices &services) {
    if (!config.packer) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto path = detail::decodeOrThrow<Path>(request, "archive.entries");
    std::vector<ArchiveEntry> batch;
    batch.reserve(detail::kArchiveBatchSize);
    bool pipeBroken = false;
    config.packer->listEntries(
        path.path,
        [&](ArchiveEntry entry) -> bool {
            if (services.isCancelled() || pipeBroken) {
                return false;
            }
            batch.push_back(std::move(entry));
            if (batch.size() >= detail::kArchiveBatchSize) {
                ArchiveEntries frame{.entries = std::move(batch)};
                batch.clear();
                batch.reserve(detail::kArchiveBatchSize);
                if (state->sendChunk(frame.toJson()) != detail::ChunkSendStatus::Sent) {
                    pipeBroken = true;
                    return false;
                }
            }
            return !services.isCancelled();
        },
        services);
    services.throwIfCancelled();
    if (!pipeBroken) {
        static_cast<void>(state->sendFinalPayload(ArchiveEntries{.entries = std::move(batch)}.toJson()));
    }
}

void PluginServer::Impl::dispatchArchiveExtract(
    const Request &request,
    const std::shared_ptr<detail::RequestState> &state,
    detail::RequestHostServices &services) {
    if (!config.packer) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto job = detail::decodeOrThrow<Extract>(request, "archive.extract");
    config.packer->extract(job.archive, job.entry, job.destination, services);
    services.throwIfCancelled();
    static_cast<void>(state->sendFinalEmpty());
}

void PluginServer::Impl::dispatchArchivePack(const Request &request,
                                             const std::shared_ptr<detail::RequestState> &state,
                                             detail::RequestHostServices &services) {
    auto *writable = dynamic_cast<WritablePackerPlugin *>(config.packer.get());
    if (writable == nullptr) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto job = detail::decodeOrThrow<Pack>(request, "archive.pack");
    const PackerOptions opts{.savePaths = job.savePaths,
                             .compressionLevel = job.compressionLevel};
    writable->pack(job.archive, job.files, opts, services);
    services.throwIfCancelled();
    static_cast<void>(state->sendFinalEmpty());
}

void PluginServer::Impl::dispatchViewerPriority(
    const Request &request,
    const std::shared_ptr<detail::RequestState> &state,
    detail::RequestHostServices &services) {
    if (!config.viewer) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto file = detail::decodeOrThrow<ViewFile>(request, "viewer.priority");
    const ViewerPriority prio = config.viewer->priority(file.path, file.prefix, services);
    services.throwIfCancelled();
    static_cast<void>(state->sendFinalPayload(ViewPriority{.priority = prio}.toJson()));
}

void PluginServer::Impl::dispatchViewerRender(const Request &request,
                                              const std::shared_ptr<detail::RequestState> &state,
                                              detail::RequestHostServices &services) {
    if (!config.viewer) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto file = detail::decodeOrThrow<ViewFile>(request, "viewer.render");
    const ViewerContent rendered = config.viewer->render(file.path, file.options, services);
    services.throwIfCancelled();
    static_cast<void>(state->sendFinalPayload(rendered.toWire().toJson()));
}

void PluginServer::Impl::dispatchContentFields(const Request &request,
                                               const std::shared_ptr<detail::RequestState> &state) {
    if (!config.content) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    Fields wireFields;
    for (const auto &desc : config.content->fields()) {
        wireFields.fields.push_back(
            Field{.id = desc.id.value, .displayName = desc.displayName, .kind = desc.kind});
    }
    static_cast<void>(state->sendFinalPayload(wireFields.toJson()));
}

void PluginServer::Impl::dispatchContentValue(const Request &request,
                                              const std::shared_ptr<detail::RequestState> &state,
                                              detail::RequestHostServices &services) {
    if (!config.content) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }
    const auto ask = detail::decodeOrThrow<FieldRequest>(request, "content.value");
    const auto value = config.content->value(FieldId{.value = ask.field}, ask.path, services);
    services.throwIfCancelled();
    if (value) {
        static_cast<void>(state->sendFinalPayload(FieldValueDTO{.value = *value}.toJson()));
    } else {
        static_cast<void>(state->sendFinalEmpty());
    }
}

int PluginServer::Impl::run(ShellFds fds) {
    // Ignore SIGPIPE once so broken stdout reports EPIPE instead of killing the process.
    static_cast<void>(std::signal(SIGPIPE, SIG_IGN));

    // Reset per-run state in case run() is invoked sequentially in tests.
    {
        const std::scoped_lock lock(helloMutex);
        hostHello = HostHello{};
    }
    {
        const std::scoped_lock lock(queueMutex);
        taskQueue.clear();
        queuedBytes = 0;
        queueClosed = false;
    }
    {
        const std::scoped_lock lock(heartbeatMutex);
        heartbeatEntries.clear();
        heartbeatStop = false;
    }
    {
        const std::scoped_lock lock(connectMutex);
        fsConnectState = detail::ConnectState::Idle;
    }

    detail::ShutdownPipe shutdownPipe;
    detail::ServerWriter writer(fds.out, shutdownPipe);

    std::size_t workerCount = options.maxConcurrentRequests;
    if (workerCount == 0) {
        const auto hw = static_cast<std::size_t>(std::thread::hardware_concurrency());
        workerCount = std::clamp(hw, detail::kMinDefaultWorkers, detail::kMaxDefaultWorkers);
    }

    std::vector<std::jthread> workers;
    workers.reserve(workerCount);
    for (std::size_t i = 0; i < workerCount; ++i) {
        workers.emplace_back([this] { workerLoop(); });
    }
    std::jthread heartbeatThread([this] { heartbeatLoop(); });

    int exitCode = 0;
    QByteArray header;
    QByteArray body;
    for (;;) {
        const auto hdrStatus = detail::readExact(
            fds.in, shutdownPipe.readFd(), header, kFrameHeaderBytes, /*allowCleanEof=*/true);
        if (hdrStatus == detail::ReadStatus::CleanEof) {
            exitCode = 0;
            break;
        }
        if (hdrStatus != detail::ReadStatus::Ok) {
            exitCode = 1;
            break;
        }
        std::size_t length = 0;
        try {
            length = frameLength(header);
        } catch (const PluginError &) {
            exitCode = 1;
            break;
        }
        const auto bodyStatus = detail::readExact(
            fds.in, shutdownPipe.readFd(), body, length, /*allowCleanEof=*/false);
        if (bodyStatus != detail::ReadStatus::Ok) {
            exitCode = 1;
            break;
        }
        const auto request = decodeRequest(body);
        if (!request) {
            continue; // match plugin_shell and tc4mac: unreadable request envelope is skipped
        }
        if (request->method == method::hello) {
            handleHello(*request, writer);
        } else if (request->method == method::cancel) {
            handleCancel(*request);
        } else {
            enqueueRequest(*request, writer);
        }
        if (writer.broken()) {
            exitCode = 1;
            break;
        }
    }

    // 1. Stop heartbeat thread cleanly.
    {
        const std::scoped_lock lock(heartbeatMutex);
        heartbeatStop = true;
    }
    heartbeatCv.notify_all();
    if (heartbeatThread.joinable()) {
        heartbeatThread.join();
    }

    // 2. Request cancellation on every in-flight request (outside inFlightMutex).
    std::vector<std::shared_ptr<detail::RequestState>> running;
    {
        const std::scoped_lock lock(inFlightMutex);
        running.reserve(inFlight.size());
        for (const auto &[id, state] : inFlight) {
            running.push_back(state);
        }
    }
    for (const auto &state : running) {
        state->stopSource.request_stop();
    }

    // 3. Close task queue and join all workers so every in-flight callback has settled.
    {
        const std::scoped_lock lock(queueMutex);
        queueClosed = true;
    }
    queueCv.notify_all();
    for (auto &worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }

    {
        const std::scoped_lock lock(inFlightMutex);
        inFlight.clear();
    }

    // 4. Close leaked read handles, abort leaked write handles, and disconnect FS.
    cleanUpFileSystemHandlesAndDisconnect();

    return writer.broken() ? 1 : exitCode;
}

PluginServer::PluginServer(PluginServerConfig config, PluginServerOptions options)
    : impl_(std::make_unique<Impl>(std::move(config), options)) {}

PluginServer::~PluginServer() = default;
PluginServer::PluginServer(PluginServer &&) noexcept = default;
PluginServer &PluginServer::operator=(PluginServer &&) noexcept = default;

int PluginServer::run(ShellFds fds) {
    return impl_->run(fds);
}

} // namespace tc4::pluginsdk
