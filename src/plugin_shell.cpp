#include "tc4/pluginsdk/plugin_shell.hpp"

#include <QJsonDocument>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <exception>
#include <iterator>
#include <mutex>
#include <utility>

#include <unistd.h>

namespace tc4::pluginsdk {
namespace {
// Exactly `count` bytes, or false at end of input.
bool readFully(int fd, QByteArray &buffer, std::size_t count) {
    buffer.resize(static_cast<qsizetype>(count));
    std::size_t got = 0;
    while (got < count) {
        const ssize_t n =
            ::read(fd, std::next(buffer.data(), static_cast<std::ptrdiff_t>(got)), count - got);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        got += static_cast<std::size_t>(n);
    }
    return true;
}

// One writer at a time, whole frames: a deferred responder's thread and the
// shell's own interleave replies without tearing a frame.
std::mutex &writeLock() {
    static std::mutex lock;
    return lock;
}

[[nodiscard]] bool writeFully(int fd, const QByteArray &bytes) {
    const std::scoped_lock guard(writeLock());
    std::size_t done = 0;
    const auto total = static_cast<std::size_t>(bytes.size());
    while (done < total) {
        const ssize_t n = ::write(
            fd, std::next(bytes.constData(), static_cast<std::ptrdiff_t>(done)), total - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}
} // namespace

struct Responder::State {
    int id = 0;
    int outFd = 1;
    std::atomic<bool> answered{false};
    std::atomic<bool> deferred{false};
    std::atomic<bool> broken{false};
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the shell's own call
Responder::Responder(int requestId, int outFd) : state_(std::make_shared<State>()) {
    state_->id = requestId;
    state_->outFd = outFd;
}

void Responder::reply(const QJsonObject &payload) {
    send(Response{.id = state_->id,
                  .payload = QJsonDocument(payload).toJson(QJsonDocument::Compact),
                  .error = std::nullopt,
                  .isFinal = true});
    state_->answered = true;
}

void Responder::replyEmpty() {
    send(Response{
        .id = state_->id, .payload = std::nullopt, .error = std::nullopt, .isFinal = true});
    state_->answered = true;
}

void Responder::chunk(const QJsonObject &payload) {
    send(Response{.id = state_->id,
                  .payload = QJsonDocument(payload).toJson(QJsonDocument::Compact),
                  .error = std::nullopt,
                  .isFinal = false});
}

void Responder::fail(ErrorKind kind, std::string detail) {
    send(Response{.id = state_->id,
                  .payload = std::nullopt,
                  .error = ErrorPayload{.kind = kind, .detail = std::move(detail)},
                  .isFinal = true});
    state_->answered = true;
}

Responder Responder::deferred() {
    state_->deferred = true;
    return *this;
}

bool Responder::answered() const noexcept {
    return state_->answered.load();
}

bool Responder::isDeferred() const noexcept {
    return state_->deferred.load();
}

bool Responder::broken() const noexcept {
    return state_->broken.load();
}

void Responder::send(const Response &response) {
    if (!writeFully(state_->outFd, checkedFrame(encode(response)))) {
        state_->broken = true; // the host is gone: nothing further can be answered
    }
}

int runShell(const Handler &handle, ShellFds fds) {
    // A host that went away makes a write fail, which `broken()` reports;
    // the default SIGPIPE would end the process before it could say so.
    static_cast<void>(std::signal(SIGPIPE, SIG_IGN));
    QByteArray header;
    QByteArray body;
    while (readFully(fds.in, header, kFrameHeaderBytes)) {
        std::size_t length = 0;
        try {
            length = frameLength(header);
        } catch (const PluginError &) {
            return 1; // a host that frames wrongly is not a host worth answering
        }
        if (!readFully(fds.in, body, length)) {
            break;
        }
        const auto request = decodeRequest(body);
        if (!request) {
            continue; // as the published shell: an unreadable request is skipped
        }
        Responder responder(request->id, fds.out);
        try {
            handle(*request, responder);
        } catch (const PluginError &error) {
            responder.fail(error.kind(), error.detail());
        } catch (const std::exception &error) {
            responder.fail(ErrorKind::Failed, error.what());
        }
        if (!responder.answered() && !responder.isDeferred()) {
            responder.fail(ErrorKind::NotSupported, request->method);
        }
        if (responder.broken()) {
            return 1;
        }
    }
    return 0;
}

int runShell(const Handler2 &handle, ShellFds fds) {
    NoHostServices services;
    return runShell(
        [&](const Request &request, Responder &responder) { handle(request, responder, services); },
        fds);
}

} // namespace tc4::pluginsdk
