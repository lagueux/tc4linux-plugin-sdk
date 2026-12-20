# tc4linux Plugin SDK

Standalone MIT-licensed C++23 plugin SDK for [tc4linux](https://github.com/lagueux/tc4linux) over Wire SDK 2. Depends only on `Qt6::Core` and POSIX — writing a plugin never requires `tc4linux` internals or a `QCoreApplication` event loop.

## Supported Toolchain Floor

- **CMake:** `>= 3.22`
- **C++23 compiler:** `GCC >= 12, or Clang >= 16 with libstdc++ (or libc++ >= 18)`
- **Qt:** `Qt6::Core >= 6.4` (`tc4linux` L-ADR-2 floor: Qt `6.8`)
- **Platform:** Linux (POSIX)

## The Four Plugin Interfaces

| Interface | TC Equivalent | Purpose |
|---|---|---|
| `FileSystemPlugin` | WFX | Browsable virtual file system (read-only core + 5 opt-in traits) |
| `PackerPlugin` / `WritablePackerPlugin` | WCX | Archive browsing, extraction, and optional creation |
| `ViewerPlugin` | WLX | File rendering for Lister (F3) and Quick View (Ctrl+Q) |
| `ContentProvider` | WDX | Custom columns, searchable fields, and Multi-Rename `[=field]` values |

One plugin process may implement any combination of the four interfaces.

### Capability Derivation

File-system mutations and archive creation are opt-in by interface:

- `WritableFileSystem` (`fscap::write`)
- `DeletableFileSystem` (`fscap::remove`)
- `DirectoryCreatingFileSystem` (`fscap::makeDirectory`)
- `RenamableFileSystem` (`fscap::rename`)
- `ResumableFileSystem` (`fscap::resume`)
- `WritablePackerPlugin` (`pkcap::create`)

`PluginServer` derives the handshake capability bits automatically from the interfaces implemented and refuses any undeclared operation with `ErrorKind::NotSupported` before calling plugin code, so declared capabilities and runtime behavior can never disagree.

## Quick Start

```cpp
#include <tc4/pluginsdk/pluginsdk.hpp>

int main() {
    tc4::pluginsdk::PluginServer server(tc4::pluginsdk::PluginServerConfig{
        .id = "com.example.myplugin",
        .displayName = "My Plugin",
        .fileSystem = std::make_shared<MyFileSystem>(),
        .content = std::make_shared<MyContentProvider>(),
    });
    return server.run();
}
```

See [samples/memoryfs/main.cpp](samples/memoryfs/main.cpp) for a complete working example exercising file-system operations, pull-based reads, staged writes, content fields, negotiated keep-alives, and cancellation.

## Keep-Alives, Cancellation & Write Safety

- **Negotiated keep-alives & `std::stop_token`:** At handshake (`hello`), the host advertises supported services in `HostHello.services` (`hostsvc::singleReplyKeepAlive`, `hostsvc::requestCancellation`). Every plugin callback receives `HostServices &services`:
  - Check `services.isCancelled()` or wait on `services.stopToken()` (driven by wire `method::cancel` and EOF shutdown), and throw `PluginError(ErrorKind::Cancelled, {})` (or call `services.throwIfCancelled()`).
  - Call `services.report(Progress{...})` or `services.keepAlive()` on long single-reply operations (`fs.openRead`, `fs.readChunk`, `fs.writeChunk`, `fs.commitWrite`, `fs.delete`, `fs.rename`, `archive.extract`, `archive.pack`, `viewer.render`). Keep-alive frames are emitted only when the host negotiated `hostsvc::singleReplyKeepAlive`; when `report()` returns `false`, stop and throw `PluginError(ErrorKind::Cancelled, {})`.
- **Bounded automatic heartbeats (`maxAutoKeepAlive`):** `PluginServer` runs a shared heartbeat thread that emits empty non-final keep-alives every `keepAliveInterval` (default `30 s`) on negotiated long single-reply calls, capped at `maxAutoKeepAlive` (default `10 min`) measured from the last plugin-originated `report()` or `keepAlive()` call. Long C-library loops should still emit periodic `report()`/`keepAlive()` calls to refresh that window; once `maxAutoKeepAlive` elapses without plugin activity, automatic heartbeats stop so the host's 180 s inactivity timeout catches genuinely deadlocked plugins. Set `keepAliveInterval` or `maxAutoKeepAlive` to `0 ms` to disable automatic heartbeats. Set `minReportInterval` (default `0 ms`) if you want `PluginServer` to coalesce rapid `report()` loops.
- **Host services on SDK 2:** `services.log(...)` writes structured lines to `stderr` (never `stdout`). `services.request(...)` and `services.secret(...)` return `std::nullopt` (SDK 2 has no reverse channel).
- **Staged writes, failed commits, and queue overflow:**
  - Written bytes must stay invisible under the target path until `PluginWriteStream::commit()` succeeds and vanish on `abort()`.
  - If `commit()` throws, the writer handle remains registered so a subsequent `fs.abortWrite` still calls `stream->abort()`; further `fs.writeChunk` or `fs.commitWrite` calls on that failed handle fail cleanly with `ErrorKind::Failed`.
  - If `maxQueuedBytes` (default `64 MiB`) rejects a `fs.writeChunk` with `ErrorKind::Failed`, that writer handle is poisoned so subsequent `writeChunk`/`commitWrite` calls fail with `ErrorKind::Failed` (preventing files with holes) while `fs.abortWrite` still succeeds and cleans up the stream.

## Linux `.tc4lplugin` Bundle Layout

`tc4linux` loads plugins from directory bundles named `<Name>.tc4lplugin` installed in `~/.config/tc4linux/plugins/`:

```text
MemoryFS.tc4lplugin/
└── Contents/
    ├── Linux/
    │   └── SamplePluginMemoryFS     # regular file, mode 0755, zero symlinks
    └── Resources/
        └── manifest.json            # regular file with "executable": "SamplePluginMemoryFS"
```

The SDK exports a reusable CMake helper `tc4_pluginsdk_add_tc4lplugin_bundle(...)` (available via both `FetchContent` and `find_package`) that assembles a symlink-free `.tc4lplugin` bundle at build time with `0755` permissions on the binary.

## CMake Integration

### Option 1: `FetchContent`

```cmake
include(FetchContent)
FetchContent_Declare(
  tc4pluginsdk
  GIT_REPOSITORY https://github.com/lagueux/tc4linux-plugin-sdk.git
  GIT_TAG        1.0.0
)
FetchContent_MakeAvailable(tc4pluginsdk)

add_executable(MyPlugin main.cpp)
target_link_libraries(MyPlugin PRIVATE tc4::pluginsdk)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET MyPlugin
  BUNDLE_NAME MyPlugin
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
```

When consumed as a subproject, `TC4_PLUGINSDK_BUILD_TESTS`, `TC4_PLUGINSDK_BUILD_SAMPLES`, `TC4_PLUGINSDK_INSTALL`, and `TC4_PLUGINSDK_WERROR` default to `OFF`.

### Option 2: Installed `find_package`

```sh
cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build build
cmake --install build
```

```cmake
find_package(tc4pluginsdk 1.0 CONFIG REQUIRED)

add_executable(MyPlugin main.cpp)
target_link_libraries(MyPlugin PRIVATE tc4::pluginsdk)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET MyPlugin
  BUNDLE_NAME MyPlugin
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
```

## Building & Testing Locally

```sh
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Catch2 v3 is resolved via `find_package(Catch2 3 QUIET)` with a pinned `FetchContent` fallback (`v3.16.0`). For offline builds with an extracted local Catch2 source directory (pass the extracted directory, not a tarball):

```sh
cmake -B build -G Ninja \
  -DFETCHCONTENT_SOURCE_DIR_CATCH2=/path/to/extracted/Catch2-3.16.0
```

## License

MIT. See [LICENSE](LICENSE).
