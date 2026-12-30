"""Starts and stops the packaged library, exactly as shipped, the way the launcher does.

usage: package_run.py <libminecraftpe.so> <libc++_shared.so> <launcher test library> <libLiveReroll_x_arm64.so>
"""
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from process import GAME, PACKED, SLOT_AT, call, hooks, m, ok, packed, passed, signed, text  # noqa: E402

words = lambda i: m.cstr(call("l_text", i))
page = lambda: {n["id"]: n for n in json.loads(words(3))["nodes"]}
inside = lambda a: PACKED <= a < PACKED + packed.size
before = {n: m.u64(at) for n, at in SLOT_AT.items()}

mod = m.call(packed.exports["PLGetModRegistration"])
ok(inside(mod), "the library hands out its registration")
ok(call("l_phase", mod, 0) == 1, "load")
ok(sorted(hooks) == sorted((0x7c11edc, 0x7c12ff0, 0x9b8df14, 0x9b900c0, 0xfa567d0)), "five functions hooked")
ok(all(inside(m.u64(at)) for at in SLOT_AT.values()), "every table slot changed")
ok(any("ready on Minecraft 1.26.71.1" in line for line in m.log), f"start-up line in the log: {m.log}")

ok(call("l_phase", mod, 1) == 1, "enable")
ok(words(0) == "LiveReroll.main" and words(1) == "LiveReroll" and words(2) == "LiveReroll", "menu module and its owner")
ok("all game functions found" in page()["status"]["description"], "status line")
ok(page()["trading.size"]["current_value"] == "100", "default size")

shown = call("l_count", 0)
call("l_change", text("keep_trades"), text("true"))
ok(call("l_count", 0) == shown + 1 and page()["keep_trades"]["current_value"] == "true", "a setting reaches the menu")
call("l_change", text("enchanting.size"), text("150"))
call("l_change", text("trading.reset"), text(""))
ok(page()["enchanting.size"]["current_value"] == "150", "a slider value is kept")
call("l_change", text("trading.place_x"), text("0.03"))
call("l_change", text("trading.placement"), text("free"))
ok(page()["trading.place_x"]["current_value"] == "0.03" and page()["trading.place_x"]["step"] == "0.01", "steps of 0.01")
ok("trading.nudge_x" not in page() and page()["trading.size"]["visible_when"], "in the ? place there is nothing to move")
call("l_change", text("hotkey"), text("46"))
ok(call("l_key", 46, 1) & 1 == 0, "the reroll key is left to the game while no window is open")
call("l_toggle", 0)
ok("Switched off" in page()["status"]["description"], "switched off in the menu")
call("l_toggle", 1)

ok(call("l_phase", mod, 2) == 1 and words(4) == "LiveReroll.main", "disable takes the module out of the menu")
ok(call("l_phase", mod, 1) == 1 and call("l_phase", mod, 2) == 1, "enable and disable again")
ok(call("l_phase", mod, 3) == 1, "unload")
print(f"packaged library: {len(passed)} checks passed")
