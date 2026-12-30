#!/usr/bin/env python3
"""Builds the arm64 library and the three release files.

usage: build_release.py --ndk <NDK folder> [--out dist] [--preloader <real libpreloader.so>]
"""
import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SKIP = {"__pycache__", ".git", "build", "build-host", "dist"}


def run(*command):
    subprocess.run([str(c) for c in command], check=True)


def add(archive, path, name, executable=False):
    info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = 3
    info.external_attr = (0o100755 if executable else 0o100644) << 16
    archive.writestr(info, path.read_bytes(), compresslevel=9)


def sources():
    for path in sorted(ROOT.rglob("*")):
        parts = path.relative_to(ROOT).parts
        # The Preloader headers have no licence upstream: tools/fetch_sdk.sh gets them.
        if path.is_file() and not SKIP & set(parts) and parts[:2] != ("third_party", "preloader"):
            yield path


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--ndk", type=pathlib.Path, default=os.environ.get("ANDROID_NDK_HOME"))
    a.add_argument("--out", type=pathlib.Path, default=ROOT / "dist")
    a.add_argument("--preloader", type=pathlib.Path)
    a = a.parse_args()
    if not a.ndk:
        sys.exit("give the NDK folder with --ndk")
    ndk = pathlib.Path(a.ndk).resolve()
    manifest = json.loads((ROOT / "manifest.json").read_text())
    name, version, entry = manifest["name"], manifest["version"], manifest["entry"]

    run(ROOT / "tools/fetch_sdk.sh")
    run(sys.executable, ROOT / "tools/make_config.py", "--check")
    a.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        build = pathlib.Path(work)
        run("cmake", "-S", ROOT, "-B", build, "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-28",
            "-DANDROID_STL=c++_shared", "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_TOOLCHAIN_FILE={ndk}/build/cmake/android.toolchain.cmake")
        run("cmake", "--build", build, "--target", name, "-j", os.cpu_count() or 2)
        strip = next(ndk.glob("toolchains/llvm/prebuilt/*/bin/llvm-strip"))
        run(strip, "--strip-unneeded", build / entry)
        shutil.copyfile(build / entry, a.out / f"lib{name}_{version}_arm64.so")
        with zipfile.ZipFile(a.out / f"{name}_{version}.levipack", "w") as pack:
            add(pack, ROOT / "manifest.json", f"{name}/manifest.json")
            add(pack, build / entry, f"{name}/{entry}", True)
            for f in ("config.json", "config.schema.json"):
                add(pack, ROOT / "config" / f, f"{name}/config/{f}")
    with zipfile.ZipFile(a.out / f"{name}_{version}_src.zip", "w") as archive:
        for path in sources():
            add(archive, path, f"{name}_{version}_src/{path.relative_to(ROOT).as_posix()}", os.access(path, os.X_OK))
    run(sys.executable, ROOT / "tests/check_package.py", a.out, *([a.preloader] if a.preloader else []))


if __name__ == "__main__":
    main()
