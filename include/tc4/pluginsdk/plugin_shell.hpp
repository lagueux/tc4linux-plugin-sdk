#pragma once

#include "tc4/pluginsdk/host_services.hpp"
#include "tc4/pluginsdk/wire.hpp"

#include <QJsonObject>

#include <functional>
#include <memory>
#include <string>

// The author shell (Plugin System §6): the part of every plugin that is the
// same — read framed requests from standard input, dispatch, write framed
// replies to standard output. A plugin's main() is a handler and one call.
namespace tc4::pluginsdk {

// How a handler answers one request: a final reply, intermediate chunks
// before it, or a failure. Exactly one final answer per request. Copies
// share the request's state, so a handler may answer from another thread
// (a streaming listing, a slow backend) once it has told the shell so with
// `deferred()`; every write is one whole frame under one lock.
class Responder {
  public:
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the shell's own call
    Responder(int requestId, int outFd);
    void reply(const QJsonObject &payload);
    void replyEmpty();
    void chunk(const QJsonObject &payload); // isFinal: false
    void fail(ErrorKind kind, std::string detail);
    // The responder to answer with later, from any thread: the shell then
    // leaves this request to the handler instead of failing it as unanswered.
    [[nodiscard]] Responder deferred();
    [[nodiscard]] bool answered() const noexcept;
    [[nodiscard]] bool isDeferred() const noexcept;
    // True once a reply could not be written: the host closed its end.
    [[nodiscard]] bool broken() const noexcept;

  private:
    struct State;
    void send(const Response &response);

    std::shared_ptr<State> state_;
};

using Handler = std::function<void(const Request &request, Responder &responder)>;

// The wire's two ends: standard input and output unless a test says otherwise.
struct ShellFds {
    int in = 0;
    int out = 1;
};

// Runs the loop until standard input closes. A handler that throws
// PluginError fails its request with it; any other exception fails it as
// Failed; a handler that neither answers nor defers fails it as
// NotSupported. Returns the process exit code.
int runShell(const Handler &handle, ShellFds fds = {});
using Handler2 = std::function<void(const Request &, Responder &, HostServices &)>;
int runShell(const Handler2 &handle, ShellFds fds = {});

} // namespace tc4::pluginsdk
