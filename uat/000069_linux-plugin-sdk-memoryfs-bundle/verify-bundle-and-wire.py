#!/usr/bin/env python3
"""Verify a tc4linux .tc4lplugin bundle and talk SDK 2 wire to its executable.

Usage:
  verify-bundle-and-wire.py BUNDLE.tc4lplugin [--expect-entry NAME ...]
                            [--expect-stderr TEXT]

Checks (stdlib only):
  1. Layout: Contents/Resources/manifest.json + Contents/Linux/<executable>
     (regular file, mode 0755), zero symlinks or special files, no extra files
     besides the optional Contents/CHECKSUMS + Contents/CHECKSUMS.minisig seal.
  2. Wire: framed hello (services = keep-alive | cancel) answers sdkVersion 2
     with the manifest id; fs.list "/" streams entries ending in exactly one
     isFinal frame; clean stdin EOF exits 0.
  3. stderr isolation: every stdout byte is a well-formed frame, and any
     --expect-stderr text appears on stderr only, never on stdout.
Exit status 0 means PASS.
"""

import argparse
import base64
import json
import os
import stat
import struct
import subprocess
import sys
import threading

MAX_FRAME = 64 * 1024 * 1024
SEAL_FILES = {"Contents/CHECKSUMS", "Contents/CHECKSUMS.minisig"}
FAILURES = []


def check(condition, message):
    print(("PASS  " if condition else "FAIL  ") + message)
    if not condition:
        FAILURES.append(message)
    return condition


def verify_layout(bundle):
    check(os.path.isdir(bundle) and not os.path.islink(bundle), f"bundle is a real directory: {bundle}")
    files, specials, links = [], [], []
    for root, dirs, names in os.walk(bundle, followlinks=False):
        for name in dirs + names:
            path = os.path.join(root, name)
            rel = os.path.relpath(path, bundle).replace(os.sep, "/")
            mode = os.lstat(path).st_mode
            if stat.S_ISLNK(mode):
                links.append(rel)
            elif stat.S_ISREG(mode):
                files.append(rel)
            elif not stat.S_ISDIR(mode):
                specials.append(rel)
    check(not links, f"zero symlinks (found {links})")
    check(not specials, f"zero special files (found {specials})")

    manifest_path = os.path.join(bundle, "Contents", "Resources", "manifest.json")
    if not check(os.path.isfile(manifest_path), "Contents/Resources/manifest.json is a regular file"):
        return None
    with open(manifest_path, "rb") as handle:
        manifest = json.loads(handle.read())
    for key in ("id", "displayName", "version", "types", "executable"):
        check(key in manifest, f"manifest has '{key}'")
    exe_name = manifest.get("executable", "")
    check(bool(exe_name) and "/" not in exe_name, f"manifest executable is a leaf name: {exe_name!r}")

    exe_rel = f"Contents/Linux/{exe_name}"
    exe_path = os.path.join(bundle, exe_rel)
    if check(os.path.isfile(exe_path) and not os.path.islink(exe_path), f"{exe_rel} is a regular file"):
        mode = stat.S_IMODE(os.lstat(exe_path).st_mode)
        check(mode == 0o755, f"{exe_rel} mode is 0755 (got {mode:04o})")

    extra = sorted(set(files) - {"Contents/Resources/manifest.json", exe_rel} - SEAL_FILES)
    check(not extra, f"no unexpected files (found {extra})")
    return manifest, exe_path


def frame(obj):
    body = json.dumps(obj, separators=(",", ":")).encode()
    return struct.pack(">I", len(body)) + body


def request(req_id, method, payload):
    raw = b"" if payload is None else json.dumps(payload, separators=(",", ":")).encode()
    return frame({"id": req_id, "method": method, "payload": base64.b64encode(raw).decode()})


class FrameReader:
    def __init__(self, stream):
        self.stream = stream
        self.raw = bytearray()

    def read_exact(self, count):
        data = bytearray()
        while len(data) < count:
            chunk = self.stream.read(count - len(data))
            if not chunk:
                raise EOFError(f"stdout closed after {len(data)}/{count} bytes")
            data += chunk
        self.raw += data
        return bytes(data)

    def next(self):
        (length,) = struct.unpack(">I", self.read_exact(4))
        if length == 0 or length > MAX_FRAME:
            raise ValueError(f"frame length out of range: {length}")
        envelope = json.loads(self.read_exact(length))
        payload = envelope.get("payload")
        if payload is not None:
            envelope["payload"] = json.loads(base64.b64decode(payload)) if payload else None
        if "isFinal" in envelope and not isinstance(envelope["isFinal"], bool):
            raise ValueError("isFinal is not a boolean")
        envelope.setdefault("isFinal", True)
        return envelope


def verify_wire(manifest, exe_path, expect_entries, expect_stderr):
    proc = subprocess.Popen([exe_path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    stderr_chunks = []
    drain = threading.Thread(target=lambda: stderr_chunks.append(proc.stderr.read()), daemon=True)
    drain.start()
    timer = threading.Timer(20.0, proc.kill)
    timer.start()
    reader = FrameReader(proc.stdout)
    try:
        proc.stdin.write(request(1, "hello", {"hostVersion": "1.0.0", "minimumSDKVersion": 2,
                                              "sdkVersion": 2, "services": 3}))
        proc.stdin.flush()
        hello = reader.next()
        check(hello.get("id") == 1 and hello["isFinal"] and "error" not in hello, "hello answered with one final frame")
        info = hello.get("payload") or {}
        check(info.get("sdkVersion") == 2, f"hello sdkVersion == 2 (got {info.get('sdkVersion')})")
        check(info.get("id") == manifest.get("id"), f"hello id matches manifest ({info.get('id')!r})")
        check("fileSystemCapabilities" in info, "hello advertises fileSystemCapabilities")

        proc.stdin.write(request(2, "fs.list", {"path": "/"}))
        proc.stdin.flush()
        names, finals, frames = [], 0, 0
        while True:
            reply = reader.next()
            if reply.get("id") != 2:
                continue
            frames += 1
            check("error" not in reply, f"fs.list frame {frames} carries no error")
            for entry in (reply.get("payload") or {}).get("entries", []):
                names.append(entry["name"])
            if reply["isFinal"]:
                finals += 1
                break
        check(finals == 1, "fs.list ends with exactly one isFinal frame")
        check(bool(names), f"fs.list returned entries: {names}")
        for expected in expect_entries:
            check(expected in names, f"fs.list contains {expected!r}")

        proc.stdin.close()
        trailing = proc.stdout.read()
        check(trailing == b"", f"no stray stdout bytes after final frame ({len(trailing)} bytes)")
        code = proc.wait()
        check(code == 0, f"clean stdin EOF exits 0 (got {code})")
    finally:
        timer.cancel()
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        drain.join(5)

    stderr_text = b"".join(stderr_chunks).decode(errors="replace")
    if expect_stderr:
        check(expect_stderr in stderr_text, f"stderr carries {expect_stderr!r}")
        check(expect_stderr.encode() not in bytes(reader.raw), "stderr text never appears on stdout")
    check(True, f"stdout was {len(reader.raw)} bytes of well-formed frames only")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("bundle")
    parser.add_argument("--expect-entry", action="append", default=[])
    parser.add_argument("--expect-stderr", default="")
    args = parser.parse_args()

    print(f"== {args.bundle}")
    layout = verify_layout(os.path.abspath(args.bundle))
    if layout:
        try:
            verify_wire(*layout, args.expect_entry, args.expect_stderr)
        except (EOFError, ValueError, OSError, json.JSONDecodeError) as error:
            check(False, f"wire exchange failed: {error}")
    print("RESULT: " + ("PASS" if not FAILURES else f"FAIL ({len(FAILURES)} checks)"))
    return 0 if not FAILURES else 1


if __name__ == "__main__":
    sys.exit(main())
