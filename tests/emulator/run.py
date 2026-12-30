"""Runs the mod's arm64 code against the real game library.

usage: run.py <libminecraftpe.so> <libc++_shared.so> <libLiveRerollTest.so>
"""
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from process import (FN, GAME, MOD, SLOT_AT, SLOTS, T, call, hooks, m, mod, ok, passed, setting,  # noqa: E402
                     signed)

# ---- the game functions that need a running world, replaced by the harness
for at, name in ((0xbb19f10, "fake_generateTrades"), (0xfa5238c, "fake_recalculate"), (0x1001255c, "fake_saveItem"),
                 (0x100092f0, "fake_loadItem"), (0xfff06a8, "fake_assignItem"), (0x10008d50, "fake_assignItem"), (0x1000e690, "fake_setCount"),
                 (0xfff543c, "fake_itemName"), (0xed062dc, "fake_serverOpen"), (0x10008d00, "fake_copyItem"),
                 (0x100185d4, "fake_destroyItem"), (0x1000e548, "fake_isNull"), (0xfc3054c, "fake_playerLevel"),
                 (0xfaa0c60, "fake_charge"), (0xfaa0cbc, "fake_isFree"), (0xfaa0cf8, "fake_yes"),
                 (0xfa95520, "fake_nothing"), (0xbb19128, "fake_setTier"), (0xed02078, "fake_nothing"),
                 (0x921d77c, "fake_tick"), (0x9b901e0, "fake_tick"), (0xa4fc208, "fake_openTrading"),
                 (0xff661cc, "fake_tick"), (0xfd48978, "fake_enchantNames"), (0x9bc6c04, "fake_title"), (0x1001b994, "fake_nothing"),
                 (0x7c11edc, "fake_nothing"), (0x9b8df14, "fake_nothing"), (0x7c12ff0, "fake_nothing"),
                 (0x9b900c0, "fake_nothing")):
    # Screens are hooked by the mod; there the stand-in is the original behind the hook.
    if at in (0x7c11edc, 0x9b8df14, 0x7c12ff0, 0x9b900c0):
        continue
    m.redirect(GAME + at, T(name))
result_updates = []

print("installing on the real library ...", flush=True)
error = m.cstr(call("t_install"))
ok(error == "", f"every function and table was recognised: {error}")
ok(sorted(hooks) == sorted((0x7c11edc, 0x7c12ff0, 0x9b8df14, 0x9b900c0, 0xfa567d0)), "five hooks")
for n, at in SLOT_AT.items():
    ok(MOD <= m.u64(at) < MOD + mod.size, f"slot {n} points into the mod")


def tick():
    m.time += 50_000_000
    call("t_callSlot", SLOTS["ServerTickA"], call("t_serverPlayer"))


# ---- screens: the constructor's body is skipped, the mod's part runs on the real registration code
def make_screen(kind):
    ctor, dtor = ("EnchantScreenCtor", "EnchantScreenDtor") if kind == 0 else ("TradeScreenCtor", "TradeScreenDtor")
    screen, manager = m.malloc(0x1220), m.malloc(0x200)
    m.write(screen, b"\0" * 0x1220)
    m.write(manager, b"\0" * 0x200)
    for table in range(0x600, 0xa00, 0x10):  # empty hash tables start with a load factor of 1
        pass
    for at in (0x640, 0x850):
        m.write(screen + at, struct.pack("<f", 1.0))
    m.write(manager + 0xa0, struct.pack("<QQ", call("t_client", 0), call("t_client", 1)))
    m.write(screen + 0xe90, struct.pack("<Q", manager))
    body = {FN[ctor], FN[dtor]}
    for at in body:
        gate = m.stubs[f"original_{at:x}"]
        m.python.pop(gate, None)
        m.write(gate, struct.pack("<I", 0xd65f03c0))
    m.call(FN[ctor], screen)
    return screen, manager


def entries(screen, first):
    """Walks one of the screen's hash tables: {name hash: node}."""
    out, node = {}, m.u64(screen + first)
    while node:
        out[m.u32(node + 0x10)] = node
        node = m.u64(node)
    return out


def fnv(s):
    h = 0x811c9dc5
    for c in s.encode():
        h = (h ^ c) * 0x01000193 & 0xffffffff
    return h


class Button:
    def __init__(self, kind):
        self.kind = kind
        self.screen, self.manager = make_screen(kind)
        self.bindings, self.handlers = entries(self.screen, 0x840), entries(self.screen, 0x630)
        self.event = "button.livereroll_enchant" if kind == 0 else "button.livereroll_trade"

    def value(self, name, single=False):
        node = self.bindings[fnv(name)]
        getter = m.u64(node + 0x28)  # the pair of callables behind the game's binding object
        ok(m.call(m.u64(m.u64(getter + 0x40) + 16), getter + 0x40) & 1, f"{name} has a condition that holds")
        return m.call(m.u64(m.u64(getter) + 16), getter, single=single)

    def shown(self, name="#livereroll_visible"):
        return bool(self.value(name) & 1)

    def tip(self):
        node = self.bindings[fnv("#livereroll_tip")]
        getter = m.u64(node + 0x28)
        out = m.malloc(24)
        from unicorn.arm64_const import UC_ARM64_REG_X8
        m.uc.reg_write(UC_ARM64_REG_X8, out)
        m.call(m.u64(m.u64(getter) + 16), getter)
        raw = m.read(out, 24)
        if raw[0] & 1:
            size, data = struct.unpack_from("<QQ", raw, 8)
            s = m.read(data, size).decode()
        else:
            s = raw[1:1 + (raw[0] >> 1)].decode()
        return s

    def press(self):
        node = self.handlers[fnv(self.event)]
        first = m.u64(node + 0x18)
        ok(m.u64(node + 0x20) - first == 0x40, "one handler")
        return m.call(m.u64(m.u64(first) + 16), first, 0)

    def frame(self):
        return call("t_callSlot", SLOTS["EnchantTick" if self.kind == 0 else "TradeTick"], self.screen) & 1

    def close(self):
        m.call(FN["EnchantScreenDtor" if self.kind == 0 else "TradeScreenDtor"], self.screen)


STATUS = lambda: m.cstr(call("t_status"))
sells = lambda client, n: [signed(call("t_sells", client, i)) for i in range(n)]
nets = lambda client, n: [call("t_netId", client, i) & 0xffffffff for i in range(n)]
count = lambda i: signed(call("t_count", i))
PACKETS, REOPENED, CHARGED, OPTIONS, REFRESHES, LEVELS = range(6)

# ================================================================ enchanting
print("enchanting ...", flush=True)
call("t_openEnchanting", 1234)
b = Button(0)
ok(len(b.bindings) == 14 and len(b.handlers) == 1, "the game's own code stored 14 bindings and one button")
b.frame()
ok(not b.shown(), "no server player seen yet: hidden, as on a remote server")
b.press()
tick()
ok(signed(call("t_seed")) == 1234, "a press without authority changes nothing")
b.frame()
for _ in range(4):
    b.frame()
ok(b.shown() and not b.shown("#livereroll_free_visible"), "own world: the button appears")
ok(b.value("#livereroll_enabled") & 1, "and is enabled")
ok(b.tip() == "Rawak semula sihir", "tooltip in the device language")
ok(abs(b.value("#livereroll_size_38", True) - 0.95) < 1e-6 and abs(b.value("#livereroll_size_10", True) - 0.25) < 1e-6 and abs(b.value("#livereroll_size_24", True) - 0.6) < 1e-6, "size")
ok(b.press() == 1, "the press is handled")
b.press()
ok(signed(call("t_seed")) == 1234, "nothing happens on the interface thread")
tick()
first = signed(call("t_seed"))
ok(first not in (0, 1234) and count(OPTIONS) == 1, "one new seed, options worked out once")
tick()
ok(signed(call("t_seed")) == first, "two presses in one frame are one reroll")
ok(b.frame() == 1, "new options: draw again")
ok("shown after" in STATUS(), "latency is measured: " + STATUS())
seeds = {first}
for _ in range(100):
    b.frame()
    b.press()
    tick()
    seeds.add(signed(call("t_seed")))
ok(len(seeds) == 101, "100 presses, 100 different seeds")

call("t_player", 2, 0)
setting("enchanting.cost", 3)
for _ in range(5):
    b.frame()
ok(b.shown() and not b.value("#livereroll_enabled") & 1, "too few levels: visible but locked")
before = signed(call("t_seed"))
b.press(), tick()
ok(signed(call("t_seed")) == before and count(CHARGED) == 0, "and nothing is taken")
call("t_player", 9, 0)
for _ in range(5):
    b.frame()
b.press(), tick()
ok(signed(call("t_seed")) != before and count(LEVELS) == 6, "the price is taken once")
call("t_player", 0, 1)
for _ in range(5):
    b.frame()
b.press(), tick()
ok(count(LEVELS) == 0, "Creative does not pay")
setting("enchanting.cost", 0)

before = signed(call("t_seed"))
b.frame(), b.press()
call("t_table", 1, 0)
tick()
ok(signed(call("t_seed")) == before and "error" in STATUS(), "no usable options: the old seed comes back")
for _ in range(5):
    b.frame()
ok(not b.value("#livereroll_enabled") & 1, "an item that cannot be enchanted locks the button")
call("t_table", 0, 0)
call("t_openEnchanting", 77)
for _ in range(5):
    b.frame()
b.press()
rows = [m.cstr(call("t_enchantText", b.screen, i)) for i in range(4)]
ok(rows == ["Sharpness III", "Sharpness I, Unbreaking I", "ancient berate 2", ""],
   f"every enchantment by name; without one the game's own text: {rows}")
setting("enabled", "false")
ok(m.cstr(call("t_enchantText", b.screen, 0)) == "ancient berate 0", "switched off: the game's own text")
setting("enabled", "true")
for x, share in (("0.03", 0.003), ("-5.0", -0.5), ("7", 0.5)):
    setting("enchanting.nudge_x", x), b.frame()
    ok(abs(b.value("#livereroll_x", True) - share) < 1e-6, f"fine move by {x}")
b.close()
tick()
ok(signed(call("t_seed")) == 77, "closing the window cancels the tap")
ok(m.call(m.u64(m.u64(m.u64(b.bindings[fnv("#livereroll_visible")] + 0x28)) + 16), m.u64(b.bindings[fnv("#livereroll_visible")] + 0x28)) & 1 == 0,
   "bindings of a closed window are harmless")

# ================================================================ trading
print("trading ...", flush=True)
N = 6
setting("luck", 0), setting("mix_trades", "false"), setting("keep_trades", "true")  # first the plain reroll
call("t_player", 0, 0)
call("t_villager", 0, 0, 0)
call("t_openTrading", 2, 2, 2)
ok(sells(0, N) == sells(1, N) and nets(0, N) == nets(1, N), "the opening packet of the real game code reaches the client list")
b = Button(1)
for _ in range(5):
    b.frame()
ok(b.shown() and b.value("#livereroll_enabled") & 1, "fresh villager: button ready")
old_sells, old_nets, packets = sells(0, N), nets(0, N), count(PACKETS)
b.press(), tick()
ok(not set(sells(0, N)) & set(old_sells) and not set(nets(0, N)) & set(old_nets), "every offer is new")
ok(sells(1, N) == sells(0, N) and nets(1, N) == nets(0, N), "the open window's list is the same as the server's")
ok(count(PACKETS) == packets + 1 and count(REOPENED) == 0, "one packet, and the window is not opened again")
call("t_select", 9)
updates = []
m.redirects[FN["TradeResult"]] = None
m.uc.hook_add(4, lambda *_: updates.append((m.uc.reg_read(199), m.uc.reg_read(200))), begin=T("fake_nothing"), end=T("fake_nothing"))
ok(b.frame() == 1, "new offers: draw again")
ok(signed(call("t_selected")) == 0, "a selection outside the list goes back to the first row")
ok(updates, "the result slot is worked out again")
ok(b.frame() == 0, "and only once")

call("t_use", 1, 3, 0)
call("t_use", 3, 0, 2)
for _ in range(5):
    b.frame()
kept, kept_net = sells(0, N), nets(0, N)
b.press(), tick()
now = sells(0, N)
ok([i for i in range(N) if now[i] == kept[i]] == [1, 3], "used and demanded offers stay in their rows")
ok(signed(call("t_uses", 0, 1)) == 3 and signed(call("t_uses", 1, 1)) == 3, "with their stock")
ok(nets(0, N)[1] == kept_net[1] and nets(1, N) == nets(0, N), "and their id")
b.frame()

call("t_villager", 1, 40, 0)
for _ in range(5):
    b.frame()
kept = sells(0, N)
b.press(), tick()
now = sells(0, N)
ok([i for i in range(N) if now[i] == kept[i]] == [0, 1, 2, 3], "a villager that has traded keeps the levels it reached")
ok(signed(call("t_tier", 0)) == 1 and signed(call("t_experience")) == 40, "level and experience stay")
setting("keep_trades", "false")
for _ in range(5):
    b.frame()
kept = sells(0, N)
b.press(), tick()
ok(not set(sells(0, N)) & set(kept) and sells(1, N) == sells(0, N), "nothing to keep: every level changes, used offers too")
ok(signed(call("t_uses", 0, 1)) == 0, "with new stock")
call("t_use", 1, 3, 0)
setting("keep_trades", "true")
call("t_villager", 2, 90, 0)
for _ in range(5):
    b.frame()
ok(b.shown() and not b.value("#livereroll_enabled") & 1 and "Keep used trades" in STATUS(), "everything locked: button locked")
kept, packets = nets(0, N), count(PACKETS)
b.press(), tick()
ok(nets(0, N) == kept and count(PACKETS) == packets, "and nothing changes")

print("lucky and mixed trades ...", flush=True)
SELL, SECOND, FIELD = 0x100, 0x80, lambda row, offset, client=0: signed(call("t_field", client, row, offset))
part = lambda row, offset, client=0: signed(call("t_part", client, row, offset))
setting("keep_trades", "false"), setting("luck", 100)
for _ in range(5):
    b.frame()
prizes, enchanted = set(), 0
live = None
for turn in range(60):
    b.press(), tick(), b.frame()
    for row in range(N):
        prizes.add(part(row, SELL))
        ok(part(row, SELL) >= 3000 and part(row, SECOND) == 0 and part(row, 0) == 1, "a prize for one thing")
        ok(signed(call("t_amount", 0, row, 0)) == 1 and FIELD(row, 0x198) == 1 and FIELD(row, 0x19c) == 0, "one piece of it")
        ok(1 <= FIELD(row, 0x188) <= 3 and FIELD(row, 0x184) == 0 and FIELD(row, 0x180) == [0, 0, 1, 1, 2, 2][row], "stock and level")
    enchants = [(signed(call("t_enchant", i, 0)), signed(call("t_enchant", i, 1))) for i in range(8)]
    enchants = [e for e in enchants if e[0] >= 0]
    enchanted += bool(enchants)
    ok(all(0 <= i < 42 and 1 <= level <= 5 for i, level in enchants) and len({i for i, _ in enchants}) == len(enchants),
       "enchantments written the way the game reads them")
    ok(sells(1, N) == sells(0, N) and nets(1, N) == nets(0, N), "the screen shows the same")
    if turn == 40:
        live = len(m.live)
ok(len(prizes) > 25 and enchanted > 20, f"many different prizes: {len(prizes)}, {enchanted} with enchantments")
ok(abs(len(m.live) - live) <= 4, "building items leaves no memory behind")
call("t_same", 0, 1)
setting("luck", 50)
b.press(), tick(), b.frame()
lucky = [part(row, SELL) >= 3000 for row in range(N)]
ok(all((FIELD(row, 0x198) == 1) == lucky[row] for row in range(N)), "the others keep their price")

setting("luck", 0)
call("t_same", 1, 1)
b.press(), tick(), b.frame()
ok(sells(0, N) == [50 + i for i in range(N)], "a table with one choice gives the same offers")
b.press(), tick(), b.frame()
ok(sells(0, N) == [50 + i for i in range(N)], "again, without help from others")
setting("mix_trades", "true")
b.press(), tick(), b.frame()
now = sells(0, N)
ok(not set(now) & {50 + i for i in range(N)} and len(set(now)) == N and sells(1, N) == now, "with help every row is new")
ok([FIELD(row, 0x180) for row in range(N)] == [0, 0, 1, 1, 2, 2], "each from the same level")
ok(m.cstr(call("t_tables")) == "|".join(["trading/economy_trades/librarian_trades.json"] * 2), "the villager keeps its own table")
live = len(m.live)
for _ in range(30):
    b.press(), tick(), b.frame()
ok(abs(len(m.live) - live) <= 4, "mixing leaves no memory behind")
call("t_same", 0, 1)

print("add-on traders ...", flush=True)
for shape in ((3, 1, 2), (1, 0, 0), (2, 5, 4), (2, 2, 2)):
    call("t_tiers", *shape)
    b.press(), tick()
    ok(b.frame() == 1 and signed(call("t_rows", 0)) == sum(shape) == signed(call("t_rows", 1)), f"another number of offers: {shape}")
    ok(nets(1, sum(shape)) == nets(0, sum(shape)), "both lists agree")
setting("keep_trades", "true")
call("t_villager", 0, 0, 0), call("t_use", 3, 1, 0)
kept = part(3, SELL)
call("t_tiers", 1, 2, 0)
for _ in range(5):
    b.frame()
b.press(), tick(), b.frame()
ok(signed(call("t_rows", 0)) == 3 and [part(row, SELL) for row in range(3)].count(kept) == 1 and
   signed(call("t_uses", 0, [part(row, SELL) for row in range(3)].index(kept))) == 1, "a used offer moves to a row of its level")
before = nets(0, 3)
call("t_tiers", 4, 0, 0)
b.press(), tick(), b.frame()
ok(nets(0, 3) == before and "no room" in STATUS(), "no room for a kept offer: nothing changes")
setting("keep_trades", "false")
call("t_tiers", 2, 2, 2)
b.press(), tick(), b.frame()
setting("luck", 100)
call("t_same", 0, 900)
b.press(), tick(), b.frame()
ok(all(part(row, 0) == 900 and signed(call("t_amount", 0, row, 0)) == 1 for row in range(N)), "an add-on's own currency, one piece")
setting("luck", 0), call("t_same", 0, 1)
b.press(), tick(), b.frame()
ok(signed(call("t_openOld", 555)) == 11, "a trader made for the old window opens in the new one, on both sides")
ok(signed(call("t_openOld", 556)) == 0, "something that is no trader is left alone")
setting("enabled", "false")
ok(signed(call("t_openOld", 555)) == 0, "switched off: the old window")
setting("enabled", "true"), setting("keep_trades", "true")
opened = count(REOPENED)
call("t_openTrading", 2, 2, 2)
for _ in range(5):
    b.frame()

print("open levels ...", flush=True)
real = lambda: [call("t_tierOpen", b.screen, i) & 1 for i in range(5)]
seen = lambda: [call("t_tierShown", b.screen, i) & 1 for i in range(5)]
call("t_villager", 0, 3, 0)
ok(signed(call("t_level", b.manager)) == 2 and real() == [1, 1, 1, 0, 0] and seen() == [1] * 5, "own world: every level is open")
ok(m.cstr(call("t_title", b.screen)) == "Librarian - 0", "the title keeps the level the villager has")
ok(signed(call("t_tier", 0)) == 0 and signed(call("t_tier", 1)) == 0, "the villager itself is not changed")
setting("enabled", "false")
ok(real() == [1, 0, 0, 0, 0] and seen() == [1, 1, 0, 0, 0], "switched off: the game's own locks")
setting("enabled", "true")
m.time += 5_000_000_000  # no server tick any more: the world runs somewhere else
ok(real() == [1, 0, 0, 0, 0] and seen() == [1] * 5, "world of someone else: every level is listed, its locks stay")
tick()
ok(real() == [1, 1, 1, 0, 0], "own world again")
b.close()

call("t_villager", 0, 0, 1)
call("t_openTrading", 6, 0, 0)
b = Button(1)
for _ in range(5):
    b.frame()
call("t_use", 2, 1, 0)
kept = sells(0, N)
b.press(), tick()
ok([i for i in range(N) if sells(0, N)[i] == kept[i]] == [2], "wandering trader: only the used offer stays")
setting("wandering_trader", "false")
for _ in range(5):
    b.frame()
ok(not b.value("#livereroll_enabled") & 1, "wandering traders can be switched off")
setting("wandering_trader", "true")
call("t_villager", 0, 0, 0)
for _ in range(5):
    b.frame()

for failure, words in ((1, "gave no offers"), (2, "error")):
    kept = nets(0, N)
    call("t_table", failure, 0)
    b.frame(), b.press(), tick()
    ok(nets(0, N) == kept and words in STATUS(), f"failure {failure}: old offers stay ({words})")
call("t_table", 0, kept := sells(0, N)[2])
b.frame(), b.press(), tick()
now = sells(0, N)
ok(now.count(kept) == 1 and now == sells(1, N), "a kept offer never appears twice, even if the table repeats it")
call("t_table", 0, 0)
b.frame()

# closed while the answer is on its way
call("t_deliver", 0)
b.press(), tick()
call("t_deliver", 1)
b.frame(), b.press()
call("t_closeServer")
kept = nets(0, N)
tick()
ok(nets(0, N) == kept and "closed" in STATUS(), "the server window is gone: refused")

call("t_openTrading", 2, 2, 2)
b.close()
b = Button(1)
for _ in range(5):
    b.frame()
b.press()
m.time += 5_000_000_000
kept = nets(0, N)
tick()
ok(nets(0, N) == kept, "a tap older than three seconds is dropped")
for _ in range(5):
    b.frame()
b.press(), tick(), b.frame()
live = len(m.live)
for _ in range(100):
    b.press(), tick(), b.frame()
    ok(nets(0, N) == nets(1, N), "both lists agree")
ok(abs(len(m.live) - live) <= 4, f"100 rerolls leave no memory behind ({live} -> {len(m.live)} blocks)")

setting("trading.placement", "free")
b.frame()
ok(not b.shown() and b.shown("#livereroll_free_visible"), "free place")
ok(abs(b.value("#livereroll_free_x", True) - 0.92) < 1e-6, "right side of the screen")
setting("trading.place_x", "5.21"), setting("trading.size", 200), b.frame()
ok(abs(b.value("#livereroll_free_x", True) - 0.521) < 1e-6 and abs(b.value("#livereroll_size_20", True) - 1.0) < 1e-6, "moved and enlarged at once")
for at, edge in (("0.0", 0.5), ("10.0", -0.5), ("4.999999", 0.0), ("1.0E-2", 0.499)):
    setting("trading.place_y", at), b.frame()
    where = b.value("#livereroll_free_y", True)
    ok(abs(where - round(float(at), 2) / 10) < 1e-6 and abs(b.value("#livereroll_free_inset_y", True) - edge) < 1e-6,
       f"position {at}: the button's edge meets the edge of the area")
setting("trading.nudge_x", "3")
ok(b.value("#livereroll_x", True) == 0, "the trading button cannot be moved out of the ? place")
setting("trading.button", "false"), b.frame()
ok(not b.shown("#livereroll_free_visible"), "button hidden")
setting("trading.button", "true"), setting("trading.enabled", "false"), b.frame()
ok(not b.shown("#livereroll_free_visible"), "trading switched off")
kept = nets(0, N)
b.press(), tick()
ok(nets(0, N) == kept, "a press on a switched-off screen does nothing")
setting("trading.enabled", "true"), b.frame()
call("t_active", 0)
b.press(), tick()
ok(nets(0, N) == kept and b.frame() == 0, "mod disabled: nothing happens")
call("t_active", 1)

ok(count(REOPENED) == opened, "no reroll ever opened the window again")
call("t_openAgain")
ok(count(REOPENED) == opened + 1, "opening a merchant yourself still works")

schema = json.loads(m.cstr(call("t_menu")))
ok(schema["version"] == 2 and len({n["id"] for n in schema["nodes"]}) == len(schema["nodes"]), "menu page is valid")
ok(all(n["category"] in {c["id"] for c in schema["categories"]} for n in schema["nodes"]), "menu categories exist")
b.close()
print(f"emulator: {len(passed)} checks passed")
