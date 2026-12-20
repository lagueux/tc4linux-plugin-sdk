#pragma once

#include "tc4/pluginsdk/wire.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>

namespace tc4::pluginsdk {
struct Progress {
    std::string source;
    std::optional<std::string> destination = std::nullopt;
    std::optional<std::int64_t> bytesTransferred = std::nullopt;
    std::optional<std::int64_t> totalBytes = std::nullopt;
    std::optional<int> percent = std::nullopt;
};
struct LogEvent {
    enum class Kind : std::uint8_t {
        Connect,
        Disconnect,
        Details,
        TransferComplete,
        OperationComplete,
        ImportantError
    };
    Kind kind = Kind::Details;
    std::string message;
};
struct Prompt {
    enum class Kind : std::uint8_t {
        UserName,
        Password,
        Account,
        TargetDirectory,
        Url,
        ConfirmOK,
        ConfirmYesNo,
        ConfirmOKCancel
    };
    Kind kind = Kind::UserName;
    std::optional<std::string> title = std::nullopt;
    std::optional<std::string> message = std::nullopt;
    std::optional<std::string> defaultValue = std::nullopt;
};
struct SecretOperation {
    enum class Kind : std::uint8_t { Save, Load, LoadWithoutUI, Copy, Move, Delete };
    Kind kind = Kind::LoadWithoutUI;
    std::string connection;                           // source connection for Copy/Move
    std::optional<std::string> secret = std::nullopt; // Save only; never persisted by the plugin
    std::optional<std::string> destination = std::nullopt; // Copy/Move only
};

// Host services handed to plugin calls: negotiated keep-alive progress/heartbeat
// emission and cooperative cancellation via std::stop_token. Log events write to
// stderr in PluginServer; prompts and secrets have no reverse channel on SDK 2.
class HostServices {
  public:
    HostServices() = default;
    virtual ~HostServices() = default;
    HostServices(const HostServices &) = delete;
    HostServices &operator=(const HostServices &) = delete;
    HostServices(HostServices &&) = delete;
    HostServices &operator=(HostServices &&) = delete;

    // Progress + negotiated keep-alive. Resets PluginServer's automatic keep-alive
    // budget when called. Returns false once cancelled or the output pipe breaks.
    virtual bool report(const Progress &progress) = 0;

    // Empty keep-alive heartbeat (no Progress payload). Resets PluginServer's
    // automatic keep-alive budget. Returns false once cancelled or pipe broken.
    virtual bool keepAlive() { return !isCancelled(); }

    // Raw HostHello.services bitmask (unknown bits preserved).
    [[nodiscard]] virtual int grantedServices() const noexcept { return 0; }
    [[nodiscard]] bool supportsKeepAlive() const noexcept {
        return (grantedServices() & hostsvc::singleReplyKeepAlive) != 0;
    }
    [[nodiscard]] bool supportsCancellation() const noexcept {
        return (grantedServices() & hostsvc::requestCancellation) != 0;
    }
    // Throws PluginError(ErrorKind::NotSupported, ...) unless every bit in
    // requiredMask was granted by the host.
    void requireServices(int requiredMask) const;

    // Cooperative cancellation token driven by wire method::cancel and EOF shutdown.
    [[nodiscard]] virtual std::stop_token stopToken() const noexcept { return {}; }
    [[nodiscard]] bool isCancelled() const noexcept { return stopToken().stop_requested(); }
    // Throws PluginError(ErrorKind::Cancelled, {}) if cancelled.
    void throwIfCancelled() const;

    virtual void log(const LogEvent &event) = 0;
    virtual std::optional<std::string> request(const Prompt &prompt) = 0;
    virtual std::optional<std::string> secret(const SecretOperation &operation) = 0;
};

class NoHostServices final : public HostServices {
  public:
    bool report(const Progress & /*progress*/) override { return true; }
    void log(const LogEvent & /*event*/) override {}
    std::optional<std::string> request(const Prompt & /*prompt*/) override { return std::nullopt; }
    std::optional<std::string> secret(const SecretOperation & /*operation*/) override {
        return std::nullopt;
    }
};
} // namespace tc4::pluginsdk
