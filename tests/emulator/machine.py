"""A small arm64 process: loads Android libraries into Unicorn and answers the system calls they need."""
import struct

import numpy as np
from unicorn import UC_ARCH_ARM64, UC_HOOK_BLOCK, UC_HOOK_CODE, UC_MODE_ARM, UC_PROT_ALL, Uc, UcError
from unicorn.arm64_const import (UC_ARM64_REG_CPACR_EL1, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_S0,
                                 UC_ARM64_REG_SP, UC_ARM64_REG_TPIDR_EL0, UC_ARM64_REG_X0, UC_ARM64_REG_X8)

STUBS, HEAP, STACK, DONE = 0x7000_0000_0000, 0x5000_0000_0000, 0x6000_0000_0000, 0x7000_0FFF_0000
X = [UC_ARM64_REG_X0 + i for i in range(29)]


class Library:
    def __init__(self, machine, path, base):
        self.base, self.path = base, path
        d = np.fromfile(path, np.uint8)
        raw = memoryview(d)
        phoff, = struct.unpack_from("<Q", raw, 32)
        entsize, count = struct.unpack_from("<HH", raw, 54)
        self.phoff, self.phnum, loads, dyn = phoff, count, [], None
        for i in range(count):
            t, _, off, va, _, fs, ms, _ = struct.unpack_from("<IIQQQQQQ", raw, phoff + i * entsize)
            if t == 1:
                loads.append((off, va, fs, ms))
            elif t == 2:
                dyn = (off, fs)
        size = max(va + ms for _, va, _, ms in loads) + 0xffff & ~0xffff
        self.image = np.zeros(size, np.uint8)
        for off, va, fs, _ in loads:
            self.image[va:va + fs] = d[off:off + fs]
        tags = {}
        for p in range(dyn[0], dyn[0] + dyn[1], 16):
            k, v = struct.unpack_from("<qQ", raw, p)
            tags.setdefault(k, v)
        m = memoryview(self.image)
        self.tags, strtab, symtab = tags, tags[5], tags[6]

        def name(i):
            at = strtab + struct.unpack_from("<I", m, symtab + i * 24)[0]
            return bytes(m[at:at + 400]).split(b"\0")[0].decode()

        self.name = name
        tables = [(tags.get(7), tags.get(8, 0)), (tags.get(23), tags.get(2, 0))]
        self.symbolic = []
        words = self.image[: size & ~7].view(np.uint64)
        packed = []
        if 0x60000011 in tags:  # Android packed relocations
            packed = self.unpack(m, tags[0x60000011], tags[0x60000012])
        for at, n in tables:
            if not n:
                continue
            r = np.frombuffer(m, np.uint64, n // 8, at).reshape(-1, 3).copy()
            packed.append(r)
        for r in packed:
            kind = r[:, 1] & 0xffffffff
            rel = r[kind == 1027]
            words[(rel[:, 0] >> np.uint64(3)).astype(np.int64)] = rel[:, 2] + np.uint64(base)
            for where, info, add in r[(kind == 1025) | (kind == 1026) | (kind == 257)].tolist():
                self.symbolic.append((where, info >> 32, add))
        if 36 in tags:  # relr
            at, n = tags[36], tags[35]
            where = 0
            for e in np.frombuffer(m, np.uint64, n // 8, at).tolist():
                if e & 1 == 0:
                    words[e >> 3] += np.uint64(base)
                    where = e + 8
                else:
                    for b in range(63):
                        if e >> (b + 1) & 1:
                            words[(where + b * 8) >> 3] += np.uint64(base)
                    where += 63 * 8
        self.exports = {}
        self.defined = lambda i: struct.unpack_from("<IBBHQQ", m, symtab + i * 24)
        machine.uc.mem_map_ptr(base, size, UC_PROT_ALL, self.image.ctypes.data)
        self.size, self.words = size, words

    @staticmethod
    def unpack(m, at, size):
        data = bytes(m[at:at + size])
        assert data[:4] == b"APS2"
        pos = 4

        def leb():
            nonlocal pos
            r = s = 0
            while True:
                b = data[pos]
                pos += 1
                r |= (b & 0x7f) << s
                s += 7
                if not b & 0x80:
                    break
            return r - (1 << s) if b & 0x40 else r
        count, offset, add, out = leb(), leb(), 0, []
        while len(out) < count:
            n, flags = leb(), leb()
            delta = leb() if flags & 2 else 0
            info = leb() if flags & 1 else 0
            if flags & 8 and flags & 4:
                add += leb()
            elif not flags & 8:
                add = 0
            for _ in range(n):
                offset += delta if flags & 2 else leb()
                i = info if flags & 1 else leb()
                if flags & 8 and not flags & 4:
                    add += leb()
                out.append((offset, i, add & 0xffffffffffffffff))
        return [np.array(out, np.uint64).reshape(-1, 3)]

    def load_exports(self, total):
        for i in range(1, total):
            _, info, _, shndx, value, _ = self.defined(i)
            if shndx and value:
                self.exports[self.name(i)] = self.base + value


class Machine:
    def __init__(self):
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.uc.reg_write(UC_ARM64_REG_CPACR_EL1, 3 << 20)
        for at, size in ((STUBS, 0x1000_0000), (HEAP, 0x1000_0000), (STACK, 0x100_0000), (DONE & ~0xffff, 0x10000)):
            if at != DONE & ~0xffff:
                self.uc.mem_map(at, size)
        self.uc.reg_write(UC_ARM64_REG_TPIDR_EL0, STACK + 0x1000)
        self.libraries, self.stubs, self.names = [], {}, {}
        self.next_stub, self.top, self.live, self.free_lists = STUBS + 0x1000, HEAP + 0x1000, {}, {}
        self.python, self.log, self.redirects = {}, [], {}
        self.uc.mem_write(STUBS, b"\0" * 0x1000)
        self.uc.hook_add(UC_HOOK_CODE, self.on_stub, begin=STUBS, end=STUBS + 0x1000_0000 - 1)
        self.errno = self.malloc(64)
        self.lenient = False
        self.time = 10_000_000_000

    # memory
    def malloc(self, n, align=16):
        n = max(n, 1) + 15 & ~15
        bucket = self.free_lists.get(n)
        if bucket and align <= 16:
            p = bucket.pop()
        else:
            p = self.top + align - 1 & ~(align - 1)
            self.top = p + n + 16
        self.live[p] = n
        self.uc.mem_write(p, b"\xcd" * n)
        return p

    def free(self, p):
        if p:
            assert p in self.live, f"free of {p:#x}, which is not allocated"
            n = self.live.pop(p)
            self.uc.mem_write(p, b"\xdd" * n)
            self.free_lists.setdefault(n, []).insert(0, p)  # reuse late, so stale pointers show up

    def read(self, p, n):
        return bytes(self.uc.mem_read(p, n))

    def write(self, p, b):
        self.uc.mem_write(p, bytes(b))

    def u64(self, p):
        return struct.unpack("<Q", self.read(p, 8))[0]

    def u32(self, p):
        return struct.unpack("<I", self.read(p, 4))[0]

    def cstr(self, p):
        out = b""
        while True:
            c = self.read(p, 64)
            if b"\0" in c:
                return (out + c.split(b"\0")[0]).decode("utf-8", "replace")
            out += c
            p += 64

    # code
    def stub(self, name, handler):
        """Address of a function that is answered by Python: handler(machine, *x0-x7) -> x0."""
        if name in self.stubs:
            return self.stubs[name]
        at = self.next_stub
        self.next_stub += 16
        self.write(at, struct.pack("<I", 0xd65f03c0))
        self.stubs[name], self.python[at] = at, (name, handler)
        return at

    def guest(self, name, code):
        at = self.next_stub
        self.next_stub += len(code) + 15 & ~15
        self.write(at, code)
        self.stubs[name] = at
        return at

    def on_stub(self, uc, at, _size, _user):
        entry = self.python.get(at)
        if entry:
            name, handler = entry
            if handler is None and self.lenient:
                uc.reg_write(UC_ARM64_REG_X0, 1)
                return
            if handler is None:
                raise RuntimeError(f"unanswered call to {name} from {uc.reg_read(UC_ARM64_REG_LR):#x}")
            try:
                r = handler(self, *(uc.reg_read(x) for x in X[:8]))
            except BaseException as e:  # keep the reason; Unicorn swallows it otherwise
                self.failure = e
                uc.emu_stop()
                return
            if r is not None:
                uc.reg_write(UC_ARM64_REG_X0, int(r) & 0xffffffffffffffff)

    def redirect(self, at, to):
        """Runs `to` instead of the function at `at`, as an installed hook does."""
        def jump(uc, _a, _s, _u):
            if self.redirects.get(at) == "once":
                self.redirects[at] = to
                return
            uc.reg_write(UC_ARM64_REG_PC, to)
        self.redirects[at] = to
        self.uc.hook_add(UC_HOOK_CODE, jump, begin=at, end=at)

    def call(self, at, *args, single=False, limit=80_000_000):
        sp = STACK + 0xf0_0000
        self.uc.reg_write(UC_ARM64_REG_SP, sp)
        for i, a in enumerate(args):
            self.uc.reg_write(X[i], int(a) & 0xffffffffffffffff)
        end = self.stubs["__done"]
        self.uc.reg_write(UC_ARM64_REG_LR, end)
        self.failure = None
        try:
            self.uc.emu_start(at, end, count=limit)
        except UcError as e:
            if self.failure:
                raise self.failure
            pc, lr = self.uc.reg_read(UC_ARM64_REG_PC), self.uc.reg_read(UC_ARM64_REG_LR)
            raise RuntimeError(f"{e} at {self.where(pc)}, called from {self.where(lr)}") from None
        if self.failure:
            raise self.failure
        assert self.uc.reg_read(UC_ARM64_REG_PC) == end, f"did not return, at {self.where(self.uc.reg_read(UC_ARM64_REG_PC))}"
        if single:
            return struct.unpack("<f", struct.pack("<I", self.uc.reg_read(UC_ARM64_REG_S0)))[0]
        return self.uc.reg_read(UC_ARM64_REG_X0)

    def where(self, a):
        for lib in self.libraries:
            if lib.base <= a < lib.base + lib.size:
                return f"{lib.path.rsplit('/', 1)[-1]}+{a - lib.base:#x}"
        return f"{a:#x} {self.python.get(a, ('',))[0]}"

    def load(self, path, base):
        lib = Library(self, path, base)
        self.libraries.append(lib)
        return lib

    def link(self, lib, order, fallback):
        for where, symbol, add in lib.symbolic:
            name = lib.name(symbol)
            _, info, _, shndx, value, _ = lib.defined(symbol)
            target = None
            for other in order:
                if name in other.exports:
                    target = other.exports[name]
                    break
            if target is None and shndx:
                target = lib.base + value
            if target is None:
                target = self.stubs.get(name) or self.stub(name, fallback.get(name))
            lib.words[where >> 3] = np.uint64(target + add & 0xffffffffffffffff)
