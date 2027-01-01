#!/usr/bin/env python3
"""Build the libwebrtc shared library released by the encoded relay fork.

This is the fork's single-stage Linux libwebrtc build. It checks out the
pinned webrtc-sdk/webrtc tree with the pinned webrtc-build scripts, applies
the wrapper's WebRTC patch set, copies this checkout's wrapper sources into
the WebRTC tree, builds the GN ``libwebrtc`` shared library, and writes the
same ``libwebrtc-linux-x64-release.zip`` layout that
third_party/CMakeLists.txt expects.

The wrapper sources come from this checkout, so the build always uses the
commit that contains this script. The command is intentionally explicit: it
uses the same sync and patch mechanism as the upstream webrtc-build scripts
instead of keeping a second copy of those rules here. GN links with the
Chromium sysroot, so the result keeps the sysroot's glibc baseline instead
of the build host's newer symbol versions.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import time
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve()
REPO_ROOT = HERE.parents[1]
VERSIONS_PATH = REPO_ROOT / "VERSIONS"
CACHE_DIR = Path.home() / ".cache" / "sardry-webrtc"
ARTIFACT_NAME = "libwebrtc-linux-x64-release.zip"

WRAPPER_PATCHES = [
    "custom_audio_source_m150.patch",
    "add_libwebrtc_build_target.patch",
    "fix_desktop_capture_compile.patch",
    "09-vse-skip-cwnd-drop-encoded.patch",
]


def run(command: list[str], cwd: Path | None = None, env: dict | None = None):
    printable = " ".join(str(part) for part in command)
    print(f"+ {printable}", flush=True)
    subprocess.run(command, cwd=str(cwd) if cwd else None, env=env, check=True)


def clone_at(url: str, commit: str, dest: Path):
    if not (dest / ".git").is_dir():
        dest.parent.mkdir(parents=True, exist_ok=True)
        run(["git", "clone", "--quiet", url, str(dest)])
    # Pinned commits are not always reachable from the default branch (for
    # example a merge commit from a release PR), so fetch the SHA explicitly
    # instead of relying on the clone's branch history.
    run(["git", "fetch", "--quiet", "origin", commit], cwd=dest)
    run(["git", "checkout", "--quiet", "--force", commit], cwd=dest)
    run(["git", "clean", "-qdf"], cwd=dest)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def heartbeat(interval: int = 120):
    def loop():
        while True:
            time.sleep(interval)
            print(f"[heartbeat] {time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}",
                  flush=True)

    thread = threading.Thread(target=loop, daemon=True)
    thread.start()


def copy_wrapper(wrapper_dir: Path, src_dir: Path):
    target = src_dir / "libwebrtc"
    if target.exists():
        shutil.rmtree(target)
    target.mkdir(parents=True)
    for item in ("include", "src", "test", "patches", "BUILD.gn", "LICENSE"):
        source = wrapper_dir / item
        if source.is_dir():
            shutil.copytree(source, target / item)
        elif source.is_file():
            shutil.copy2(source, target / item)


def apply_patches(wrapper_dir: Path, src_dir: Path):
    for patch in WRAPPER_PATCHES:
        path = wrapper_dir / "patches" / patch
        if not path.is_file():
            raise SystemExit(f"missing wrapper patch: {path}")
        run(["git", "apply", "--ignore-whitespace", str(path)], cwd=src_dir)


def find_largest(root: Path, name: str) -> Path | None:
    matches = [path for path in root.rglob(name) if path.is_file()]
    return max(matches, key=lambda path: path.stat().st_size) if matches else None


def package(wrapper: Path, library: Path, output: Path) -> Path:
    if output.exists():
        output.unlink()
    output.parent.mkdir(parents=True, exist_ok=True)
    root = "libwebrtc-linux-x64-release"
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.write(library, f"{root}/lib/libwebrtc.so")
        for path in (wrapper / "include").rglob("*"):
            if path.is_file():
                archive.write(path, f"{root}/include/{path.relative_to(wrapper / 'include')}")
        for name in ("LICENSE", "NOTICE"):
            path = wrapper / name
            if path.is_file():
                archive.write(path, f"{root}/{name}")
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work-dir", default=str(CACHE_DIR / "linux"))
    parser.add_argument("--output", default="", help=f"zip path (default: <work-dir>/_package/{ARTIFACT_NAME})")
    args = parser.parse_args()

    versions = json.loads(VERSIONS_PATH.read_text())
    repos = versions["repositories"]
    work = Path(args.work_dir).resolve()
    work.mkdir(parents=True, exist_ok=True)

    cache_build = CACHE_DIR / f"webrtc-build-{repos['webrtc_build']['commit'][:12]}"
    clone_at(repos["webrtc_build"]["url"], repos["webrtc_build"]["commit"],
             cache_build)
    wrapper = REPO_ROOT

    heartbeat()

    env = os.environ.copy()
    run([sys.executable, str(cache_build / "scripts" / "build.py"), "sync",
         "libwebrtc_linux_x64", "--work-dir", str(work),
         "--commit", repos["webrtc"]["commit"]], env=env)

    source_root = work / "_source" / "webrtc"
    src_dir = source_root / "src"
    depot_tools = work / "_source" / "depot_tools"
    env["PATH"] = f"{depot_tools}{os.pathsep}{env.get('PATH', '')}"
    os.environ["PATH"] = env["PATH"]

    run(["git", "checkout", "--quiet", "--force", repos["webrtc"]["commit"]],
        cwd=src_dir)
    run(["git", "clean", "-qdf"], cwd=src_dir)
    copy_wrapper(wrapper, src_dir)
    apply_patches(wrapper, src_dir)

    out_dir = src_dir / "out" / "release"
    gn_args = " ".join(versions["gn_args"])
    run(["gn", "gen", str(out_dir), f"--args={gn_args}"], cwd=src_dir)
    run(["ninja", "-C", str(out_dir), "libwebrtc"], cwd=src_dir)

    library = find_largest(out_dir, "libwebrtc.so")
    if library is None:
        raise SystemExit("missing build output libwebrtc.so")

    artifact = Path(args.output).resolve() if args.output else \
        work / "_package" / ARTIFACT_NAME
    package(wrapper, library, artifact)
    print(f"asset: {artifact}")
    print(f"sha256: {sha256(artifact)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
