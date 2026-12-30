#!/usr/bin/env python3
"""Checks the three release files. usage: check_package.py <folder> [real libpreloader.so]"""
import hashlib
import json
import pathlib
import re
import struct
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def fail(text):
    sys.exit("package: " + text)


class Elf:
    def __init__(self, data):
        self.data = data
        if data[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<HH", data, 16) != (3, 183):
            fail("not an arm64 shared library")
        phoff, = struct.unpack_from("<Q", data, 32)
        size, count = struct.unpack_from("<HH", data, 54)
        self.segments = [struct.unpack_from("<IIQQQQQQ", data, phoff + i * size) for i in range(count)]
        at, length = next((s[2], s[5]) for s in self.segments if s[0] == 2)
        self.dynamic = [struct.unpack_from("<qQ", data, p) for p in range(at, at + length, 16)]
        self.tag = {}
        for k, v in self.dynamic:
            self.tag.setdefault(k, v)
        self.strings = self.offset(self.tag[5])

    def offset(self, address):
        for kind, _, off, va, _, size, *_ in self.segments:
            if kind == 1 and va <= address < va + size:
                return address - va + off
        fail(f"address {address:#x} is outside the file")

    def text(self, at):
        return self.data[self.strings + at:self.data.index(b"\0", self.strings + at)].decode()

    def needed(self):
        return [self.text(v) for k, v in self.dynamic if k == 1]

    def symbols(self):
        """[(name, is it defined here)] from the section table's .dynsym."""
        shoff, = struct.unpack_from("<Q", self.data, 40)
        size, count = struct.unpack_from("<HH", self.data, 58)
        for i in range(count):
            _, kind, _, _, at, length, _, _, _, _ = struct.unpack_from("<IIQQQQIIQQ", self.data, shoff + i * size)
            if kind == 11:
                out = []
                for p in range(at + 24, at + length, 24):
                    name, _, _, section, _, _ = struct.unpack_from("<IBBHQQ", self.data, p)
                    out.append((self.text(name), section != 0))
                return out
        fail("no symbol table")


def main():
    folder = pathlib.Path(sys.argv[1])
    source = json.loads((ROOT / "manifest.json").read_text())
    name, version = source["name"], source["version"]
    expected = {f"{name}_{version}.levipack", f"lib{name}_{version}_arm64.so", f"{name}_{version}_src.zip"}
    if {p.name for p in folder.iterdir()} != expected:
        fail(f"expected exactly {sorted(expected)}")
    with zipfile.ZipFile(folder / f"{name}_{version}.levipack") as pack:
        if pack.testzip():
            fail("damaged archive")
        names = pack.namelist()
        if any(n.startswith("/") or ".." in n.split("/") or not n.startswith(name + "/") for n in names):
            fail("a file is outside the mod folder")
        manifest = json.loads(pack.read(f"{name}/manifest.json"))
        libraries = [n for n in names if n.endswith(".so")]
        if manifest != source or libraries != [f"{name}/{manifest['entry']}"]:
            fail("manifest and library do not belong together")
        if manifest["type"] != "preload-native" or manifest["minecraft_versions"] != ["1.26.*", "1.26.7*"]:
            fail("manifest values")
        defaults = json.loads(pack.read(f"{name}/config/config.json"))
        schema = json.loads(pack.read(f"{name}/config/config.schema.json"))
        if defaults != {k: v["default"] for k, v in schema["properties"].items()}:
            fail("config and schema differ")
        library = pack.read(libraries[0])
    if (folder / f"lib{name}_{version}_arm64.so").read_bytes() != library:
        fail("the separate library is not the packaged one")
    elf = Elf(library)
    symbols = elf.symbols()
    if [s for s, defined in symbols if defined] != ["PLGetModRegistration"]:
        fail(f"exports {[s for s, defined in symbols if defined]}")
    allowed = {"libpreloader.so", "liblog.so", "libdl.so", "libm.so", "libc++_shared.so", "libc.so"}
    if set(elf.needed()) - allowed:
        fail(f"needs {elf.needed()}")
    for kind, _, off, va, _, _, _, align in elf.segments:
        if kind == 1 and (align < 16384 or (va - off) % 16384):
            fail("not aligned for 16 KB pages")
    launcher = {s for s, defined in symbols if not defined and s.startswith("_ZN2pl")}
    stub = set(re.findall(r"^export (_\S+)", (ROOT / "third_party/preloader_stub.S").read_text(), re.M))
    if launcher != stub:
        fail(f"the stub and the library differ: {launcher ^ stub}")
    if len(sys.argv) > 2:
        real = {s for s, defined in Elf(pathlib.Path(sys.argv[2]).read_bytes()).symbols() if defined}
        if launcher - real:
            fail(f"the launcher does not have {launcher - real}")
    with zipfile.ZipFile(folder / f"{name}_{version}_src.zip") as archive:
        if archive.testzip():
            fail("damaged source archive")
        inside = {n.removeprefix(f"{name}_{version}_src/") for n in archive.namelist()}
        for f in ("README.md", "LICENSE", "NOTICE.md", "CMakeLists.txt", "manifest.json", "src/mod/ModMain.cpp",
                  "docs/ABI_TABLE.md", "docs/TEST_REPORT.md", "docs/UI_PLACEMENT.md", ".github/workflows/build.yml"):
            if f not in inside:
                fail(f"source archive misses {f}")
        if any(n.endswith((".so", ".o", ".jar", ".class", ".pyc")) for n in inside):
            fail("binary in the source archive")
    print(f"package: ok, library {len(library)} bytes, sha256 {hashlib.sha256(library).hexdigest()}, "
          f"{len(launcher)} launcher functions" + (" found in the real launcher library" if len(sys.argv) > 2 else ""))


if __name__ == "__main__":
    main()
