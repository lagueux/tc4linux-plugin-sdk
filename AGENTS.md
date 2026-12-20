# tc4linux-plugin-sdk — Repository Guide

## Purpose & Architecture

`lagueux/tc4linux-plugin-sdk` is the public, MIT-licensed standalone C++23 plugin SDK for **tc4linux** (the native Linux implementation of Total Commander). It enables third-party plugin authors and the four `tc4linux-sample-*` repositories to build out-of-process tc4linux plugins without copying `tc4linux` application internals or hand-coding wire loops.

### Current Repository State
- This repository is currently scaffolded with `LICENSE` and root agent configuration files only. No `CMakeLists.txt`, source tree, or GitHub Actions workflows are committed yet.
- Initial SDK extraction, `PluginServer`, typed interfaces, standalone Catch2 tests, docs, and the `1.0.0` release are tracked in [`lagueux/tc4linux-plugin-sdk#1`](https://github.com/lagueux/tc4linux-plugin-sdk/issues/1).

### Target Architecture & Protocol Contract
- **Wire Protocol (SDK 2):** Shared byte-for-byte with `tc4linux` and `lagueux/tc4mac-plugin-sdk`. Plugins run as out-of-process children speaking 4-byte big-endian length-prefixed JSON frames over `stdin`/`stdout` pipes (`{id, method, payload}` / `{id, payload?, error?, isFinal}`), with a **64 MiB** frame cap, **8 MiB** chunks, `hello`/`HostHello` negotiation, negotiated keep-alives on long single-reply methods (180 s inactivity bound), 30 s fixed bound on quick/control methods, 180 s per stream chunk (`fs.list`, `archive.entries`), and fire-and-forget `method::cancel` mapped to per-request `std::stop_source`.
- **High-Level API (`tc4::pluginsdk`):**
  - Low-level wire framing, strict whole-number validation, DTO payloads, and manifest parser (`Qt6::Core` only, POSIX pipes).
  - High-level `PluginServer` owning framing, handshake negotiation, concurrent worker dispatch, per-request cancellation, keep-alive heartbeats, open-handle management, and clean EOF shutdown.
  - Typed plugin interfaces: `FileSystemPlugin` (with opt-in capability traits deriving handshake bits automatically), `PackerPlugin` / `WritablePackerPlugin`, `ViewerPlugin` (with `HostServices` on `viewer.render`), and `ContentProvider`.
  - Clean `SamplePluginMemoryFS` reference target (without `tc4linux` internal fault-injection knobs).
- **Universal `.tcplugin` Bundle Layout:** Linux plugins ship as `<Name>.tcplugin/` directories containing `Contents/Resources/manifest.json` and `Contents/Linux/<Name>` (owner-executable regular file), optional detached Ed25519 minisign seal (`Contents/CHECKSUMS` + `Contents/CHECKSUMS.minisig`), and **no symlinks or special files**.
- **Stack & Runtime Floor:** C++23, `Qt6::Core` only (dynamically linked under LGPL; no `Qt6::Widgets`), CMake >= 3.22, Ninja, GCC >= 12 or Clang, `x86_64` Linux (glibc 2.35 / Qt 6.8 floor), consumable via CMake `FetchContent` and `find_package` exporting `tc4::pluginsdk`.

## Links

- **Repository:** https://github.com/lagueux/tc4linux-plugin-sdk
- **GitHub Project Kanban Board:** https://github.com/users/lagueux/projects/13 (`tc4linux-sdk`)
- **Product Binder:** https://github.com/lagueux/tc4binder
  - Master specification: https://github.com/lagueux/tc4binder/blob/main/tc4--specs.md
  - Linux Plugin System specification (§6): https://github.com/lagueux/tc4binder/blob/main/tc4linux/tc4linux--specs.md#6-plugins
    - §6.1 The wire (`#61-the-wire`), §6.2 Bundle layout (`#62-bundle-layout`), §6.3 Trust and signature verification (`#63-trust-and-signature-verification`), §6.7 Samples (`#67-samples-and-what-is-not-built`)
- **Reference macOS SDK:** https://github.com/lagueux/tc4mac-plugin-sdk

## Build, Test & Preflight Commands

This repository does not yet contain `CMakeLists.txt` or `.github/workflows/`. Update this section with the exact verified configure, build, and test commands (or presets) when [`#1`](https://github.com/lagueux/tc4linux-plugin-sdk/issues/1) lands.

### Linux Toolchain Requirements
- **Compiler & Build Tools:** GCC >= 12 or Clang (C++23), CMake >= 3.22, Ninja
- **Dependencies:** `Qt6::Core` (`qt6-base-dev` on Ubuntu 26.04 / `qt6-qtbase-devel` on Fedora 43), Catch2 (standalone test suite)
- **CI:** No GitHub Actions workflows are configured yet.

### Expected Build & Test Workflow (once `#1` lands)
```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

## Hard Invariants

- **No AI attribution lines:** Never include AI attribution anywhere in commits, PR titles, PR bodies, code, or docs (no AI co-author trailers or tool-attribution footers).
- **Squash-merge only:** Pull requests merge into `main` by squash-merge only.
- **Red -> Green regression test on bug fixes:** Every bug fix must add a regression test proven to fail before the fix and pass after.
- **Never commit secrets:** Never commit tokens, credentials, private signing keys, or `.env`/`.env.local` files.
- **Never run `git clean -x` or `git clean -X`:** They destroy gitignored local tooling directories (`.claude/`, `.codex/`).
- **Public MIT hygiene:** Keep all code, tests, and docs clean for public MIT release; never commit proprietary `tc4linux` application internals, internal fault-injection test knobs, or machine-specific local paths.
- **SDK 2 wire fidelity:** Preserve exact framing (4-byte big-endian length, 64 MiB cap, 8 MiB chunks), strict whole-number validation, error kinds, and payload schemas defined in `tc4linux--specs.md` §6.1 and shared with `lagueux/tc4mac-plugin-sdk`. Never write diagnostics to `stdout` (wire frames only; logs go to `stderr`).
- **Self-contained `Qt6::Core` target:** Export `tc4::pluginsdk` cleanly for both `FetchContent` and `find_package` with only `Qt6::Core` + POSIX (no `Qt6::Widgets`, no `tc4::testsupport` or other `tc4linux` internal targets), honoring the C++23 / CMake >= 3.22 / GCC >= 12 / Qt 6.8 floor.
- **Capability honesty:** Derive handshake capability bits (`fileSystemCapabilities`, `packerCapabilities`) directly from implemented plugin traits/interfaces so advertised capabilities can never disagree with behavior.
- **Symlink-free `.tcplugin` bundle contract:** Any bundle helper or sample output must follow `Contents/Resources/manifest.json` + `Contents/Linux/<name>` with zero symlinks or special files.
