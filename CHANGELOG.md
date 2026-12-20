# Changelog

## 1.0.0

Initial standalone release of `tc4linux-plugin-sdk` (Wire SDK 2, C++23, `Qt6::Core`).

### Added

- **Low-level Wire SDK 2 (`tc4::pluginsdk`):** Extracted framing, envelopes, strict `wire_numbers` validation, all file-system / packer / viewer / content DTOs, `manifest.json` parser & `HostVersion`, `HostServices`, and `runShell` (`Responder`), 100% wire-compatible with `tc4linux` `v1.0.651`.
- **High-level `PluginServer` runtime:**
  - Length-prefixed JSON framing with `poll()` + POSIX self-pipe wakeup on broken `stdout` (`EPIPE`).
  - `hello` / `HostHello` service negotiation and pre-`hello` legacy fallback.
  - Bounded C++23 `std::jthread` worker pool with strict FIFO dispatch and non-blocking `maxQueuedBytes` overflow protection (poisoning affected write handles so partial files cannot commit).
  - Inline fire-and-forget `method::cancel` driving per-request `std::stop_token`, cancellable internal waits, cancel-while-queued short-circuiting, and leak-free cancel-vs-open/commit handling.
  - Negotiated progress keep-alives and bounded automatic heartbeats (`keepAliveInterval` default `30 s`, `maxAutoKeepAlive` default `10 min` reset on plugin `report()`/`keepAlive()` activity, optional `minReportInterval` coalescing).
  - Per-handle FIFO serialized open-handle table (`maxOpenHandles` cap, idempotent close/abort, clean EOF drain and `disconnect()`).
- **Four typed plugin interfaces:** `FileSystemPlugin` (plus 5 orthogonal opt-in traits: `WritableFileSystem`, `DeletableFileSystem`, `DirectoryCreatingFileSystem`, `RenamableFileSystem`, `ResumableFileSystem` with automatic `fscap` derivation), `PackerPlugin` / `WritablePackerPlugin` (automatic `pkcap::create` derivation), `ViewerPlugin` (with `HostServices` on `render` and typed `ViewerContent`), and `ContentProvider`.
- **CMake packaging & `.tc4lplugin` bundle helper:** `tc4::pluginsdk` target for both `FetchContent` and `find_package(tc4pluginsdk 1.0 CONFIG REQUIRED)`, plus exported `tc4_pluginsdk_add_tc4lplugin_bundle(...)` assembling symlink-free `.tc4lplugin` directory bundles (`Contents/Resources/manifest.json` + `Contents/Linux/<executable>`, mode `0755`).
- **`SamplePluginMemoryFS`:** Clean `PluginServer`-based in-memory file-system and content sample assembled as `MemoryFS.tc4lplugin`.
- **Standalone Catch2 test suite:** 10 suites covering wire framing/numbers, manifests, payloads, `PluginServer` transport/dispatch/FS/keep-alive/cancel contracts, and real-pipe `SamplePluginMemoryFS` integration.
