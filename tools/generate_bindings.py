#!/usr/bin/env python3
"""Builds src/engine/Bindings.gen.hpp and docs/ABI_RESEARCH.md's table from tools/bindings.json.

usage: generate_bindings.py <libminecraftpe.so> [--check]

Every function gets a loose pattern: page addresses, branch distances, stack frame sizes and
addresses built from a page are wildcards. The tool proves that the pattern fits the function, counts
how often it fits anywhere in the code, and reads every table slot through the relocations.
"""
import hashlib
import json
import pathlib
import re
import struct
import sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parent.parent


class Elf:
    def __init__(self, path):
        self.data = pathlib.Path(path).read_bytes()
        d = self.data
        assert d[:4] == b"\x7fELF" and d[4] == 2 and struct.unpack_from("<H", d, 18)[0] == 183, "not arm64"
        phoff, = struct.unpack_from("<Q", d, 32)
        entsize, count = struct.unpack_from("<HH", d, 54)
        self.segments, self.build_id, dynamic = [], None, None
        for i in range(count):
            t, flags, off, va, _, fs, ms, _ = struct.unpack_from("<IIQQQQQQ", d, phoff + i * entsize)
            if t == 1:
                self.segments.append((va, off, fs, flags))
            elif t == 2:
                dynamic = (off, fs)
            elif t == 4:
                p, end = off, off + fs
                while p + 12 <= end:
                    n, s, k = struct.unpack_from("<III", d, p)
                    name = d[p + 12:p + 12 + n].rstrip(b"\0")
                    body = p + 12 + (n + 3 & ~3)
                    if name == b"GNU" and k == 3:
                        self.build_id = d[body:body + s].hex()
                    p = body + (s + 3 & ~3)
        tags = {}
        for p in range(dynamic[0], dynamic[0] + dynamic[1], 16):
            k, v = struct.unpack_from("<qQ", d, p)
            tags.setdefault(k, v)
        rela = np.frombuffer(d, "<u8", tags[8] // 8, self.offset(tags[7])).reshape(-1, 3)
        rela = rela[(rela[:, 1] & 0xffffffff) == 1027]
        self.relocations = dict(zip(rela[:, 0].tolist(), rela[:, 2].tolist()))

    def offset(self, va):
        for base, off, size, _ in self.segments:
            if base <= va < base + size:
                return off + va - base
        raise KeyError(hex(va))

    def read(self, va, n):
        o = self.offset(va)
        return self.data[o:o + n]


def loosen(code):
    """Returns one entry per byte, None for a wildcard."""
    out, paged = [], set()
    for (w,) in struct.iter_unpack("<I", code):
        raw = list(w.to_bytes(4, "little"))
        rd, rn = w & 31, w >> 5 & 31
        free = [None] * 4
        if w & 0x1f000000 == 0x10000000:                                # adr, adrp
            paged.add(rd); out += free; continue
        if w & 0x7c000000 == 0x14000000 or w & 0xff000010 == 0x54000000 or w & 0x7c000000 == 0x34000000:
            out += free; continue                                       # b, bl, b.cond, cbz, tbz
        if w & 0x7f800000 == 0x11000000 and (rn in paged or rn == 31):  # add from a page or the stack
            out += free; paged.discard(rd); continue
        if w & 0x7f800000 == 0x51000000 and rn == 31:                   # sub sp
            out += free; continue
        if w & 0x3b000000 == 0x39000000 and (rn in paged or rn == 31):  # load or store there
            out += free; paged.discard(rd); continue
        if w & 0x3a000000 == 0x28000000 and rn == 31:                   # stp, ldp on the stack
            out += [raw[0], None, None, raw[3]]; continue
        paged.discard(rd)
        out += raw
    return out


def expression(pattern):
    return re.compile(b"".join(b"." if b is None else re.escape(bytes([b])) for b in pattern), re.S)


def count(elf, pattern):
    total = 0
    rx = expression(pattern)
    for va, off, size, flags in elf.segments:
        if flags & 1:
            total += sum(1 for m in rx.finditer(elf.data, off, off + size) if (m.start() - off + va) % 4 == 0)
    return total


def main():
    spec = json.loads((ROOT / "tools/bindings.json").read_text())
    elf = Elf(sys.argv[1])
    assert elf.build_id == spec["build_id"], f"build id {elf.build_id} is not {spec['build_id']}"
    assert hashlib.sha256(elf.data).hexdigest() == spec["sha256"], "this is another copy of the game library"

    functions, rows = {}, []
    for name, rva, proto, evidence, use in spec["functions"]:
        rva = int(rva, 16)
        for words in (14, 20, 28, 40):
            code = elf.read(rva, words * 4)
            for i, (w,) in enumerate(struct.iter_unpack("<I", code)):   # do not run into the next function
                if w == 0xd65f03c0 or w & 0xfc000000 == 0x14000000 and i < 3:
                    code = code[:(i + 1) * 4]
                    break
            pattern = loosen(code)
            assert expression(pattern).match(elf.read(rva, len(pattern))), name
            hits = count(elf, pattern)
            if hits == 1 or len(code) < words * 4:
                break
        literal = sum(b is not None for b in pattern)
        assert literal >= 8, name
        functions[name] = (rva, pattern, hits)
        rows.append(f"| `{name}` | `{rva:#x}` | `{proto}` | {use} | {len(pattern)} bytes, {literal} fixed, "
                    f"{'one place' if hits == 1 else str(hits) + ' places'} | {evidence} |")

    def word(p):
        return " ".join("?" if b is None else f"{b:02X}" for b in p)

    out = ["#pragma once", "// Generated by tools/generate_bindings.py from tools/bindings.json. Do not edit.",
           "#include <cstdint>", "#include <string_view>", "", "namespace livereroll::engine {", "",
           f'inline constexpr std::string_view kGameVersion = "{spec["build"]}";',
           f'inline constexpr std::string_view kBuildId = "{spec["build_id"]}";', "",
           "struct FunctionInfo {", "    std::string_view name;", "    std::uintptr_t rva;",
           "    std::string_view pattern;", "};", "", "enum class Fn : int {"]
    out += [f"    {n}," for n in functions] + ["    Count,", "};", "", "inline constexpr FunctionInfo kFunctions[] = {"]
    for n, (rva, p, _) in functions.items():
        out.append(f'    {{"{n}", {rva:#x},\n     "{word(p)}"}},')
    out += ["};", "", "enum class Table : int {"] + [f"    {n}," for n, *_ in spec["tables"]]
    out += ["    Count,", "};", "", "inline constexpr std::uintptr_t kTables[] = {"]
    trows = []
    for n, rva, what in spec["tables"]:
        assert int(rva, 16) in elf.relocations, n
        out.append(f"    {rva}, // {what}")
        trows.append(f"| `{n}` | `{rva}` | {what} |")
    out += ["};", "", "struct SlotInfo {", "    std::string_view name;", "    std::uintptr_t rva;", "    Fn function;", "};",
            "", "enum class Slot : int {"] + [f"    {n}," for n, *_ in spec["slots"]] + ["    Count,", "};", "",
            "inline constexpr SlotInfo kSlots[] = {"]
    srows = []
    for n, table, index, fn in spec["slots"]:
        at = int(table, 16) + index * 8
        assert elf.relocations[at] == functions[fn][0], f"slot {n}"
        out.append(f'    {{"{n}", {at:#x}, Fn::{fn}}},')
        srows.append(f"| `{n}` | `{table}` slot {index} | `{at:#x}` | `{fn}` |")
    out += ["};", "", "} // namespace livereroll::engine", ""]
    text = "\n".join(out)
    table = "\n".join(["| Name | Address | Function | Use | Pattern | Evidence |", "|---|---|---|---|---|---|", *rows, "",
                       "| Table | Address | Class |", "|---|---|---|", *trows, "",
                       "| Slot | Table | Address | Holds |", "|---|---|---|---|", *srows, ""])
    header, doc = ROOT / "src/engine/Bindings.gen.hpp", ROOT / "docs/ABI_TABLE.md"
    intro = (f"# Verified addresses\n\nMinecraft {spec['build']}, arm64-v8a, build id `{spec['build_id']}`. "
             "Generated by `tools/generate_bindings.py`; it fails when an address, a table slot or a pattern "
             "does not fit the library.\n\n")
    if "--check" in sys.argv:
        assert header.read_text() == text and doc.read_text() == intro + table, "generated files are out of date"
        print(f"bindings: {len(functions)} functions, {len(trows)} tables, {len(srows)} slots match the game library")
        return
    header.write_text(text)
    doc.write_text(intro + table)
    for n, (rva, p, hits) in functions.items():
        print(f"{n:20} {rva:#x} {len(p):4} bytes {hits} hit(s)")


main()
