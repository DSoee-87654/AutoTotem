"""The emulated process both emulator tests share: the game library, the C++ library, the test library (argument 3)
and, for package_run.py, the packaged mod (argument 4), with a small C library in Python."""
import json
import math
import pathlib
import random
import re
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))
from machine import Machine  # noqa: E402

GAME, CXX, MOD, PACKED = 0x1000_0000_0000, 0x2000_0000_0000, 0x3000_0000_0000, 0x4000_0000_0000
SPEC = json.loads((pathlib.Path(__file__).resolve().parents[2] / "tools/bindings.json").read_text())
FN = {n: GAME + int(a, 16) for n, a, *_ in SPEC["functions"]}
SLOTS = {n: i for i, (n, *_) in enumerate(SPEC["slots"])}
SLOT_AT = {n: GAME + int(t, 16) + i * 8 for n, t, i, _ in SPEC["slots"]}

passed = []


def ok(value, what):
    passed.append(what)
    if not value:
        raise SystemExit(f"FAILED: {what}")


m = Machine()
game, cxx, mod = m.load(sys.argv[1], GAME), m.load(sys.argv[2], CXX), m.load(sys.argv[3], MOD)
packed = m.load(sys.argv[4], PACKED) if len(sys.argv) > 4 else None


def symbols(lib):  # number of dynamic symbols, from the GNU hash table
    at = lib.tags[0x6ffffef5]
    mv = memoryview(lib.image)
    n, base, bloom, _ = struct.unpack_from("<IIII", mv, at)
    buckets = struct.unpack_from(f"<{n}I", mv, at + 16 + bloom * 8)
    last = max(buckets)
    if last < base:
        return base
    chain = at + 16 + bloom * 8 + n * 4
    while not struct.unpack_from("<I", mv, chain + (last - base) * 4)[0] & 1:
        last += 1
    return last + 1


cxx.load_exports(symbols(cxx))
mod.load_exports(symbols(mod))
if packed:
    packed.load_exports(symbols(packed))

# ---- the C library
keys, hooks, dice = {}, {}, random.Random(1)


def memcpy(m, d, s, n, *_):
    if n:
        m.write(d, m.read(s, n))
    return d


def compare(a, b):
    return (a > b) - (a < b)


def clock(m, _which, at, *_):
    m.write(at, struct.pack("<qq", m.time // 10**9, m.time % 10**9))
    return 0



def key_create(m, at, *_):
    keys[len(keys) + 1] = 0
    m.write(at, struct.pack("<I", len(keys)))
    return 0


def aligned(m, at, a, n, *_):
    m.write(at, struct.pack("<Q", m.malloc(n, max(a, 16))))
    return 0


def realloc(m, p, n, *_):
    q = m.malloc(n)
    if p:
        m.write(q, m.read(p, min(n, m.live[p])))
        m.free(p)
    return q


def calloc(m, a, b, *_):
    p = m.malloc(a * b)
    m.write(p, b"\0" * max(a * b, 1))
    return p


def hook(m, target, replacement, original, *_):
    """What the launcher's hook does: the function runs the replacement, `original` skips that."""
    def through(m, *_a):
        m.redirects[target] = "once"
    gate = m.stub(f"original_{target:x}", through)
    m.write(gate, struct.pack("<III", 0xd503201f, 0x58000050, 0xd61f0200) + struct.pack("<Q", target))
    m.next_stub += 16
    m.redirect(target, replacement)
    m.write(original, struct.pack("<Q", gate))
    hooks[target - GAME] = replacement
    return 0


def print_number(m, out, size, fmt, args, *_):
    """vsnprintf for the C++ library's number output; args is an AArch64 va_list."""
    stack, gr, vr, gr_off, vr_off = struct.unpack("<QQQii", m.read(args, 32))
    values = [m.read(gr + i, 8) for i in range(gr_off, 0, 8)], [m.read(vr + i, 8) for i in range(vr_off, 0, 16)]

    def one(match):
        kind = match[2]
        if match[1] == ".*":
            digits = struct.unpack("<q", values[0].pop(0))[0] & 0xffffffff
            return f"%.{digits}{kind}" % struct.unpack("<d", values[1].pop(0))
        if kind in "di":
            return str(struct.unpack("<q", values[0].pop(0))[0])
        return f"%{match[1]}{kind}" % struct.unpack("<d", values[1].pop(0))
    done = re.sub(r"%([.*\d]*)(?:l*)([dieEfFgG])", one, m.cstr(fmt)).encode()
    if size:
        m.write(out, done[:size - 1] + b"\0")
    return len(done)


def read_number(m, at, end, *_):
    found = re.match(r"[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?", m.cstr(at))
    if end:
        m.write(end, struct.pack("<Q", at + (len(found[0]) if found else 0)))
    from unicorn.arm64_const import UC_ARM64_REG_D0
    m.uc.reg_write(UC_ARM64_REG_D0, struct.unpack("<Q", struct.pack("<d", float(found[0]) if found else 0.0))[0])


def rounded(m, *_):
    from unicorn.arm64_const import UC_ARM64_REG_D0
    v = struct.unpack("<d", struct.pack("<Q", m.uc.reg_read(UC_ARM64_REG_D0)))[0]
    return int(math.floor(abs(v) + 0.5)) * (1 if v >= 0 else -1)


def opened(m, name, *_):
    return 7 if m.cstr(name) == "/dev/urandom" else -1


def random_bytes(m, fd, at, n, *_):
    if fd != 7:
        return -1
    m.write(at, dice.randbytes(n))
    return n


def failed(m, *_):
    m.write(m.errno, struct.pack("<i", 2))  # no such file: this process has no storage
    return -1


zero = lambda *_: 0
libc = {
    "malloc": lambda m, n, *_: m.malloc(n), "free": lambda m, p, *_: m.free(p) or 0, "calloc": calloc,
    "realloc": realloc, "posix_memalign": aligned, "aligned_alloc": lambda m, a, n, *_: m.malloc(n, a),
    "memcpy": memcpy, "memmove": memcpy, "__memcpy_chk": memcpy, "__memmove_chk": memcpy,
    "memset": lambda m, d, c, n, *_: (m.write(d, bytes([c & 255]) * n) if n else None, d)[1],
    "memcmp": lambda m, a, b, n, *_: compare(m.read(a, n), m.read(b, n)) if n else 0,
    "memchr": lambda m, p, c, n, *_: (lambda i: p + i if i >= 0 else 0)(m.read(p, n).find(bytes([c & 255]))) if n else 0,
    "strlen": lambda m, p, *_: len(m.cstr(p).encode()), "__strlen_chk": lambda m, p, *_: len(m.cstr(p).encode()),
    "strcmp": lambda m, a, b, *_: compare(m.cstr(a), m.cstr(b)),
    "clock_gettime": clock, "sysconf": lambda *_: 4096, "mprotect": zero, "__errno": lambda m, *_: m.errno,
    "getauxval": zero, "syscall": zero, "open": opened, "__open_2": opened, "read": random_bytes,
    "close": zero, "fopen": zero, "getentropy": lambda m, p, n, *_: (m.write(p, bytes(range(1, n + 1))), 0)[1],
    "arc4random": lambda m, *_: 0x1234567, "pthread_self": lambda *_: 1, "gettid": lambda *_: 1,
    "pthread_key_create": key_create, "pthread_getspecific": lambda m, k, *_: keys.get(k & 0xffffffff, 0),
    "pthread_setspecific": lambda m, k, v, *_: keys.__setitem__(k & 0xffffffff, v) or 0,
    "test_hook": hook, "test_log": lambda m, p, *_: m.log.append(m.cstr(p)) or 0,
    "strncmp": lambda m, a, b, n, *_: compare(m.read(a, n).split(b"\0")[0], m.read(b, n).split(b"\0")[0]) if n else 0,
    "__android_log_print": lambda m, _level, _tag, _format, text, *_: m.log.append(m.cstr(text)) or 1,
    # The status thread is not run here; everything it does is called directly.
    "pthread_create": lambda m, at, *_: (m.write(at, struct.pack("<Q", 99)), 0)[1], "pthread_join": zero,
    "dladdr": zero, "dlopen": zero, "stat": failed, "lstat": failed, "mkdir": failed, "rename": failed,
    "__cxa_thread_atexit_impl": zero, "strtod": read_number, "lround": rounded, "uselocale": lambda *_: 1, "vsnprintf": print_number, "__system_property_get": lambda m, _n, out, *_: (m.write(out, b"\0"), 0)[1],
}
for n in ("mutex_init", "mutex_lock", "mutex_unlock", "mutex_trylock", "mutex_destroy", "cond_broadcast", "cond_signal",
          "cond_destroy", "cond_wait", "rwlock_rdlock", "rwlock_wrlock", "rwlock_unlock", "mutexattr_init",
          "mutexattr_settype", "mutexattr_destroy", "atfork", "detach"):
    libc["pthread_" + n] = zero
libc["__cxa_atexit"] = libc["atexit"] = zero
m.guest("__done", struct.pack("<I", 0xd503201f))
m.guest("pthread_once", struct.pack("<9I", 0xb9400002, 0x34000062, 0x52800000, 0xd65f03c0, 0x52800022, 0xb9000002,
                                    0xa9bf7bfd, 0xd63f0020, 0xa8c17bfd) + struct.pack("<II", 0x52800000, 0xd65f03c0))


# the list behind dl_iterate_phdr (harness.cpp)
for i, lib in enumerate(m.libraries):
    name = m.malloc(64)
    m.write(name, b"/data/app/lib/arm64/" + pathlib.Path(lib.path).name.encode() + b"\0")
    m.write(mod.exports["test_modules"] + i * 64, struct.pack("<QQQHHI", lib.base, name, lib.base + lib.phoff, lib.phnum, 0, 0))

m.link(cxx, [cxx, mod], libc)
m.link(mod, [mod, cxx], libc)
if packed:
    m.link(packed, [packed, mod, cxx], libc)
m.link(game, [cxx], libc)


def initialise(lib):
    at, n = lib.tags.get(25), lib.tags.get(27, 0)
    for i in range(n // 8):
        f = m.u64(lib.base + at + i * 8)
        if f not in (0, 0xffffffffffffffff):
            m.call(f)


m.lenient = True  # the C++ library sets up its locales, which nothing here uses
initialise(cxx)
m.lenient = False
initialise(mod)
if packed:
    initialise(packed)
T = lambda name: mod.exports[name]
call = lambda name, *a: m.call(T(name), *a)
signed = lambda v: struct.unpack("<i", struct.pack("<I", v & 0xffffffff))[0]


def text(s):
    p = m.malloc(len(s.encode()) + 1)
    m.write(p, s.encode() + b"\0")
    return p


def setting(key, value):
    a, b = text(key), text(str(value))
    call("t_set", a, b)
    m.free(a), m.free(b)


