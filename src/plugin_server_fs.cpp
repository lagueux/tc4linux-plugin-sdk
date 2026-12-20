#include "plugin_server_internal.hpp"

#include <utility>
#include <vector>

namespace tc4::pluginsdk {
namespace {

template <typename T> T decodeOrThrow(const Request &request, const char *label) {
    const auto decoded = decodePayload<T>(request.payload);
    if (!decoded) {
        throw PluginError(ErrorKind::Failed, std::string("invalid ") + label + " payload");
    }
    return *decoded;
}

bool isReadHandleMethod(std::string_view methodName) noexcept {
    return methodName == method::readChunk || methodName == method::closeRead;
}

bool isWriteHandleMethod(std::string_view methodName) noexcept {
    return methodName == method::writeChunk || methodName == method::commitWrite ||
           methodName == method::abortWrite;
}

} // namespace

detail::HandleTicket PluginServer::Impl::reserveHandleTicket(const Request &request) {
    if (!isReadHandleMethod(request.method) && !isWriteHandleMethod(request.method)) {
        return {};
    }
    // Every handle-bearing payload carries the top-level integer key "handle".
    const auto handlePayload = decodePayload<Handle>(request.payload);
    if (!handlePayload) {
        return {};
    }
    const std::scoped_lock lock(handlesMutex);
    std::shared_ptr<detail::HandleLane> lane;
    if (isReadHandleMethod(request.method)) {
        if (const auto found = readers.find(handlePayload->handle); found != readers.end()) {
            lane = found->second.lane;
        }
    } else {
        if (const auto found = writers.find(handlePayload->handle); found != writers.end()) {
            lane = found->second.lane;
        }
    }
    if (!lane) {
        return {};
    }
    const std::scoped_lock laneLock(lane->mutex);
    const std::uint64_t ticket = lane->nextTicket++;
    lane->pendingTickets.push_back(ticket);
    return detail::HandleTicket{.lane = std::move(lane), .ticket = ticket};
}

void PluginServer::Impl::poisonWriterHandleIfWriteChunk(const Request &request) {
    if (request.method != method::writeChunk) {
        return;
    }
    // Decode only the "handle" key so an 8 MiB rejected chunk is never base64-decoded.
    const auto handlePayload = decodePayload<Handle>(request.payload);
    if (!handlePayload) {
        return;
    }
    const std::scoped_lock lock(handlesMutex);
    if (const auto found = writers.find(handlePayload->handle); found != writers.end()) {
        found->second.poisoned = true;
    }
}

FileSystemPlugin &
PluginServer::Impl::ensureFileSystemConnected(detail::RequestHostServices &services) {
    if (!config.fileSystem) {
        throw PluginError(ErrorKind::NotSupported, "fs");
    }
    for (;;) {
        {
            std::unique_lock lock(connectMutex);
            if (fsConnectState == detail::ConnectState::Connected) {
                return *config.fileSystem;
            }
            if (fsConnectState == detail::ConnectState::Idle) {
                fsConnectState = detail::ConnectState::Connecting;
                break; // this thread runs connect()
            }
            // Wait for the in-flight connect() to finish; wake immediately on cancellation.
            const bool done = connectCv.wait(lock, services.stopToken(), [&] {
                return fsConnectState != detail::ConnectState::Connecting;
            });
            if (!done) {
                throw PluginError(ErrorKind::Cancelled, {});
            }
            if (fsConnectState == detail::ConnectState::Connected) {
                return *config.fileSystem;
            }
            // Previous connect() failed and reset to Idle; loop to retry.
        }
    }

    try {
        config.fileSystem->connect(services);
    } catch (...) {
        {
            const std::scoped_lock lock(connectMutex);
            fsConnectState = detail::ConnectState::Idle;
        }
        connectCv.notify_all();
        throw;
    }

    {
        const std::scoped_lock lock(connectMutex);
        fsConnectState = detail::ConnectState::Connected;
    }
    connectCv.notify_all();
    return *config.fileSystem;
}

void PluginServer::Impl::cleanUpFileSystemHandlesAndDisconnect() noexcept {
    std::vector<std::shared_ptr<PluginReadStream>> remainingReaders;
    std::vector<std::shared_ptr<PluginWriteStream>> remainingWriters;
    {
        const std::scoped_lock lock(handlesMutex);
        remainingReaders.reserve(readers.size());
        for (auto &[id, entry] : readers) {
            remainingReaders.push_back(std::move(entry.stream));
        }
        readers.clear();
        remainingWriters.reserve(writers.size());
        for (auto &[id, entry] : writers) {
            remainingWriters.push_back(std::move(entry.stream));
        }
        writers.clear();
    }
    for (const auto &stream : remainingReaders) {
        detail::safeCloseReadStream(stream);
    }
    for (const auto &stream : remainingWriters) {
        detail::safeAbortWriteStream(stream);
    }

    bool shouldDisconnect = false;
    {
        const std::scoped_lock lock(connectMutex);
        if (fsConnectState == detail::ConnectState::Connected) {
            fsConnectState = detail::ConnectState::Idle;
            shouldDisconnect = true;
        }
    }
    if (shouldDisconnect && config.fileSystem) {
        try {
            config.fileSystem->disconnect();
        } catch (...) {
        }
    }
}

void PluginServer::Impl::dispatchFileSystem(const Request &request,
                                            const std::shared_ptr<detail::RequestState> &state,
                                            detail::RequestHostServices &services,
                                            detail::TicketGuard &ticketGuard) {
    if (!config.fileSystem) {
        throw PluginError(ErrorKind::NotSupported, request.method);
    }

    if (request.method == method::list) {
        FileSystemPlugin &fs = ensureFileSystemConnected(services);
        const auto path = decodeOrThrow<Path>(request, "fs.list");
        bool pipeBroken = false;
        fs.list(
            path.path,
            [&](std::vector<Entry> batch) -> bool {
                if (services.isCancelled() || pipeBroken) {
                    return false;
                }
                if (batch.empty()) {
                    return true; // skip empty intermediate batches
                }
                if (state->sendChunk(Entries{.entries = std::move(batch)}.toJson()) !=
                    detail::ChunkSendStatus::Sent) {
                    pipeBroken = true;
                    return false;
                }
                return !services.isCancelled();
            },
            services);
        services.throwIfCancelled();
        if (!pipeBroken) {
            static_cast<void>(state->sendFinalPayload(Entries{}.toJson()));
        }
        return;
    }

    if (request.method == method::stat) {
        FileSystemPlugin &fs = ensureFileSystemConnected(services);
        const auto path = decodeOrThrow<Path>(request, "fs.stat");
        const Entry entry = fs.stat(path.path, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalPayload(entry.toJson()));
        return;
    }

    if (request.method == method::openRead) {
        FileSystemPlugin &fs = ensureFileSystemConnected(services);
        const auto open = decodeOrThrow<OpenRead>(request, "fs.openRead");
        std::shared_ptr<PluginReadStream> stream = fs.openRead(open.path, open.offset, services);
        if (!stream) {
            throw PluginError(ErrorKind::Failed, "plugin returned null read stream");
        }
        if (services.isCancelled()) {
            detail::safeCloseReadStream(stream);
            throw PluginError(ErrorKind::Cancelled, {});
        }
        std::int64_t handleId = 0;
        bool cancelled = false;
        bool tooManyHandles = false;
        {
            const std::scoped_lock lock(handlesMutex);
            if (services.isCancelled()) {
                cancelled = true;
            } else if ((readers.size() + writers.size()) >= options.maxOpenHandles) {
                tooManyHandles = true;
            } else {
                handleId = nextHandle++;
                readers.emplace(handleId, detail::ReadHandleEntry{.stream = stream});
            }
        }
        if (cancelled) {
            detail::safeCloseReadStream(stream);
            throw PluginError(ErrorKind::Cancelled, {});
        }
        if (tooManyHandles) {
            detail::safeCloseReadStream(stream);
            throw PluginError(ErrorKind::Failed, "too many open handles");
        }
        const auto res = state->sendFinalPayload(Handle{.handle = handleId}.toJson());
        if (res != detail::FinalizeResult::SentSuccess) {
            // Cancel or pipe error won before Handle was delivered: avoid handle leak.
            std::shared_ptr<PluginReadStream> leaked;
            {
                const std::scoped_lock lock(handlesMutex);
                if (const auto found = readers.find(handleId); found != readers.end()) {
                    leaked = std::move(found->second.stream);
                    readers.erase(found);
                }
            }
            detail::safeCloseReadStream(leaked);
        }
        return;
    }

    if (request.method == method::readChunk) {
        const auto ask = decodeOrThrow<ReadChunk>(request, "fs.readChunk");
        if (ask.maxBytes <= 0) {
            throw PluginError(ErrorKind::Failed, "readChunk maxBytes must be positive");
        }
        if (!ticketGuard.waitTurn(services.stopToken())) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
        services.throwIfCancelled();
        std::shared_ptr<PluginReadStream> stream;
        {
            const std::scoped_lock lock(handlesMutex);
            const auto found = readers.find(ask.handle);
            if (found == readers.end()) {
                throw PluginError(ErrorKind::NotFound, "handle");
            }
            stream = found->second.stream;
        }
        const QByteArray data = stream->read(ask.maxBytes, services);
        services.throwIfCancelled();
        if (data.size() > ask.maxBytes) {
            throw PluginError(ErrorKind::Failed,
                              "read stream returned more bytes than maxBytes");
        }
        static_cast<void>(state->sendFinalPayload(Chunk{.data = data}.toJson()));
        return;
    }

    if (request.method == method::closeRead) {
        const auto handle = decodeOrThrow<Handle>(request, "fs.closeRead");
        if (!ticketGuard.waitTurn(services.stopToken())) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
        std::shared_ptr<PluginReadStream> removed;
        {
            const std::scoped_lock lock(handlesMutex);
            if (const auto found = readers.find(handle.handle); found != readers.end()) {
                removed = std::move(found->second.stream);
                readers.erase(found);
            }
        }
        if (removed) {
            detail::safeCloseReadStream(removed);
        }
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::openWrite) {
        auto *writable = dynamic_cast<WritableFileSystem *>(config.fileSystem.get());
        if (writable == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        static_cast<void>(ensureFileSystemConnected(services));
        const auto open = decodeOrThrow<OpenWrite>(request, "fs.openWrite");
        std::shared_ptr<PluginWriteStream> stream =
            writable->openWrite(open.path, open.resumeAt, services);
        if (!stream) {
            throw PluginError(ErrorKind::Failed, "plugin returned null write stream");
        }
        if (services.isCancelled()) {
            detail::safeAbortWriteStream(stream);
            throw PluginError(ErrorKind::Cancelled, {});
        }
        std::int64_t handleId = 0;
        bool cancelled = false;
        bool tooManyHandles = false;
        {
            const std::scoped_lock lock(handlesMutex);
            if (services.isCancelled()) {
                cancelled = true;
            } else if ((readers.size() + writers.size()) >= options.maxOpenHandles) {
                tooManyHandles = true;
            } else {
                handleId = nextHandle++;
                writers.emplace(handleId, detail::WriteHandleEntry{.stream = stream});
            }
        }
        if (cancelled) {
            detail::safeAbortWriteStream(stream);
            throw PluginError(ErrorKind::Cancelled, {});
        }
        if (tooManyHandles) {
            detail::safeAbortWriteStream(stream);
            throw PluginError(ErrorKind::Failed, "too many open handles");
        }
        const auto res = state->sendFinalPayload(Handle{.handle = handleId}.toJson());
        if (res != detail::FinalizeResult::SentSuccess) {
            std::shared_ptr<PluginWriteStream> leaked;
            {
                const std::scoped_lock lock(handlesMutex);
                if (const auto found = writers.find(handleId); found != writers.end()) {
                    leaked = std::move(found->second.stream);
                    writers.erase(found);
                }
            }
            detail::safeAbortWriteStream(leaked);
        }
        return;
    }

    if (request.method == method::writeChunk) {
        if (dynamic_cast<WritableFileSystem *>(config.fileSystem.get()) == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        const auto chunk = decodeOrThrow<WriteChunk>(request, "fs.writeChunk");
        if (!ticketGuard.waitTurn(services.stopToken())) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
        services.throwIfCancelled();
        std::shared_ptr<PluginWriteStream> stream;
        {
            const std::scoped_lock lock(handlesMutex);
            const auto found = writers.find(chunk.handle);
            if (found == writers.end()) {
                throw PluginError(ErrorKind::NotFound, "handle");
            }
            if (found->second.poisoned) {
                throw PluginError(
                    ErrorKind::Failed,
                    "write handle poisoned after rejected chunk; call fs.abortWrite");
            }
            if (found->second.commitFailed) {
                throw PluginError(ErrorKind::Failed,
                                  "write handle commit failed; call fs.abortWrite");
            }
            stream = found->second.stream;
        }
        stream->write(chunk.data, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::commitWrite) {
        if (dynamic_cast<WritableFileSystem *>(config.fileSystem.get()) == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        const auto handle = decodeOrThrow<Handle>(request, "fs.commitWrite");
        if (!ticketGuard.waitTurn(services.stopToken())) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
        services.throwIfCancelled();
        std::shared_ptr<PluginWriteStream> stream;
        {
            const std::scoped_lock lock(handlesMutex);
            const auto found = writers.find(handle.handle);
            if (found == writers.end()) {
                throw PluginError(ErrorKind::NotFound, "handle");
            }
            if (found->second.poisoned) {
                throw PluginError(
                    ErrorKind::Failed,
                    "write handle poisoned after rejected chunk; call fs.abortWrite");
            }
            if (found->second.commitFailed) {
                throw PluginError(ErrorKind::Failed,
                                  "write handle commit failed; call fs.abortWrite");
            }
            stream = found->second.stream;
        }
        try {
            stream->commit(services);
        } catch (...) {
            // Keep handle registered so follow-up fs.abortWrite reaches stream->abort(),
            // while marking commitFailed so further writeChunk/commitWrite fail cleanly.
            const std::scoped_lock lock(handlesMutex);
            if (const auto found = writers.find(handle.handle); found != writers.end()) {
                found->second.commitFailed = true;
            }
            throw;
        }
        // Commit succeeded: always remove handle even if cancel raced with completion.
        {
            const std::scoped_lock lock(handlesMutex);
            writers.erase(handle.handle);
        }
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::abortWrite) {
        if (dynamic_cast<WritableFileSystem *>(config.fileSystem.get()) == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        const auto handle = decodeOrThrow<Handle>(request, "fs.abortWrite");
        if (!ticketGuard.waitTurn(services.stopToken())) {
            throw PluginError(ErrorKind::Cancelled, {});
        }
        std::shared_ptr<PluginWriteStream> removed;
        {
            const std::scoped_lock lock(handlesMutex);
            if (const auto found = writers.find(handle.handle); found != writers.end()) {
                removed = std::move(found->second.stream);
                writers.erase(found);
            }
        }
        if (removed) {
            detail::safeAbortWriteStream(removed);
        }
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::makeDirectory) {
        auto *creator = dynamic_cast<DirectoryCreatingFileSystem *>(config.fileSystem.get());
        if (creator == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        static_cast<void>(ensureFileSystemConnected(services));
        const auto path = decodeOrThrow<Path>(request, "fs.mkdir");
        creator->makeDirectory(path.path, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::remove) {
        auto *deletable = dynamic_cast<DeletableFileSystem *>(config.fileSystem.get());
        if (deletable == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        static_cast<void>(ensureFileSystemConnected(services));
        const auto ask = decodeOrThrow<Delete>(request, "fs.delete");
        deletable->remove(ask.path, ask.isDirectory, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::rename) {
        auto *renamable = dynamic_cast<RenamableFileSystem *>(config.fileSystem.get());
        if (renamable == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        static_cast<void>(ensureFileSystemConnected(services));
        const auto ask = decodeOrThrow<Rename>(request, "fs.rename");
        renamable->rename(ask.path, ask.newPath, ask.copy, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalEmpty());
        return;
    }

    if (request.method == method::probe) {
        auto *resumable = dynamic_cast<ResumableFileSystem *>(config.fileSystem.get());
        if (resumable == nullptr) {
            throw PluginError(ErrorKind::NotSupported, request.method);
        }
        static_cast<void>(ensureFileSystemConnected(services));
        const auto path = decodeOrThrow<Path>(request, "fs.probe");
        const DestinationProbe result = resumable->probe(path.path, services);
        services.throwIfCancelled();
        static_cast<void>(state->sendFinalPayload(result.toWire().toJson()));
        return;
    }

    throw PluginError(ErrorKind::NotSupported, request.method);
}

} // namespace tc4::pluginsdk
