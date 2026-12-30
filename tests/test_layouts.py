"""The composer against Mojang's layouts and against layouts a custom interface pack might ship.

usage: test_layouts.py <compose_cli> <folder with Mojang's ui/*.json>
"""
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import ui_json  # noqa: E402

cli, ui = sys.argv[1], pathlib.Path(sys.argv[2])
checks = 0


def ok(value, what):
    global checks
    checks += 1
    if not value:
        raise SystemExit("FAILED: " + what)


def compose(path, text):
    with tempfile.NamedTemporaryFile("w", suffix=".json", encoding="utf-8") as f:
        f.write(text)
        f.flush()
        r = subprocess.run([cli, path, f.name], capture_output=True, text=True, encoding="utf-8")
    ok(r.returncode in (0, 3), f"{path}: the tool ran")
    return (r.stdout, r.stderr.strip()) if r.returncode == 0 else (None, "")


def names(controls):
    return [next(iter(c)) for c in controls]


HELP = ("how_to_play_button@common_buttons.light_text_button", "how_to_play_button@trade2.livereroll_button")


def without_ours(value):
    """Takes back exactly what the composer changes; the rest must equal the original."""
    if isinstance(value, dict):
        value = dict(value)
        if value.get("$pressed_button_name") == "button.livereroll_trade" and "bindings" in value:
            value["$pressed_button_name"] = "button.help"
            value["bindings"] = [b for b in value["bindings"] if not b["binding_name"].startswith("#livereroll_")]
            if not value["bindings"]:
                del value["bindings"]
        return {HELP[0] if k == HELP[1] else k: without_ours(v) for k, v in value.items()
                if not k.startswith("livereroll_") and not (
                    k == "$additional_screen_content" and str(v).endswith(".livereroll_overlay"))}
    if isinstance(value, list):
        return [without_ours(v) for v in value
                if not (isinstance(v, dict) and next(iter(v), "").startswith("livereroll_"))]
    return value


def readable(value):
    """Mojang's enchanting layout with the changes the composer makes to its letters."""
    if isinstance(value, dict):
        value = {k: readable(v) for k, v in value.items()}
        if value.get("font_type") == "rune":
            value["font_type"] = "default"
            if value.get("text") == "#runes":
                value |= {"font_scale_factor": 0.6, "offset": [18, 2]}
    elif isinstance(value, list):
        value = [readable(v) for v in value]
    return value


vanilla = {
    "enchanting_screen.json": ("111", "enchanting_panel_top_half", "enchanting_screen@common.inventory_screen_common"),
    "enchanting_screen_pocket.json": ("101", "enchanting_book_panel", None),
    "trade_2_screen.json": ("110", None, "trade_screen@common.inventory_screen_common"),
}
for name, (flags, host, screen) in vanilla.items():
    text = (ui / name).read_text(encoding="utf-8")
    out, report = compose("ui/" + name, text)
    ok(out is not None and report == flags, f"{name}: expected {flags}, got {report}")
    before, after = ui_json.loads(text), ui_json.loads(out)
    ok(without_ours(after) == (readable(before) if host else before), f"{name}: nothing else changed")
    ns = after["namespace"]
    if host:
        ours = after[host]["controls"][0]["livereroll_inside"]
        box = ours["controls"][0]["livereroll_place"]["controls"][0]["livereroll_box"]
        button = box["controls"][0][f"livereroll_button@{ns}.livereroll_button"]
        for axis, share in enumerate("xy"):
            size = [b["binding_name"] for b in button["bindings"] if b["binding_name_override"] == "#size_binding_" + share][0]
            base = int(size.rsplit("_", 1)[1])
            ok(base == ((24, 24) if "pocket" in name else (38, 10))[axis], f"{name}: the mod answers {size}")
            ok(abs(button["property_bag"]["#size_binding_" + share] * box["size"][axis] - base) < 0.05, f"{name}: size {base}")
        ok(("$button_content" in button) == ("pocket" not in name) and ("livereroll_icon_flat@enchanting.livereroll_icon" in after)
           == ("pocket" not in name), f"{name}: the flat button has its own picture size")
        ok('"rune"' not in out, f"{name}: no strange letters are left")
    else:
        button = after[HELP[1]]
        ok(button["size"] == [18, 18] and [b["binding_name"] for b in button["bindings"]] ==
           ["#livereroll_visible", "#livereroll_enabled"], f"{name}: the ? button keeps its size")
        ok("button.help" not in out and "livereroll_inside" not in out, f"{name}: no help button, nothing that moves")
    element = after["livereroll_button@common_buttons.light_content_button"]
    ok(element["$pressed_button_name"] == ("button.livereroll_trade" if "trade" in name else
                                           "button.livereroll_enchant"), f"{name}: event name")
    ok(element["$button_content"] == ns + ".livereroll_icon", f"{name}: icon reference")
    if screen:
        ok(after[screen]["$additional_screen_content"] == ns + ".livereroll_overlay", f"{name}: free button")
        ok(names(after["livereroll_overlay"]["controls"])[0] ==
           "livereroll_before@common.stack_splitting_overlay", f"{name}: the game's own overlay stays")
    ok(compose("ui/" + name, out)[0] is None, f"{name}: never added twice")
    ok(compose("subpacks/hd/ui/" + name, text)[0] == out, f"{name}: subpack folder")
    ok(compose("ui/x" + name, text)[0] is None, f"{name}: other files are left alone")
text = (ui / "trade_2_screen_pocket.json").read_text(encoding="utf-8")
ok("how_to_play_button@trade2.how_to_play_button" in text and compose("ui/trade_2_screen_pocket.json", text)[0] is None,
   "the touch layout uses the same button and needs no change")

# Interface packs
moved = """// my pack
{ "namespace" : "trade2",
  /* the whole right side is new { [ */
  "right_panel@common.root_panel": { "size": [ 220, 200 ], "layer": 3,
    "controls": [ { "own@common.common_panel": {} }, // comment with "quotes" ]
      { "my_help@common_buttons.light_text_button": { "size" : [ 30, "10% + 2px" ], "$button_content": "a.b",
          "$pressed_button_name" : "button.help", "bindings": [ { "binding_name": "#x" } ] } } ] },
  "trade_screen@common.inventory_screen_common": { "$additional_screen_content": "my_pack.extra", "layer": 2 }
}"""
out, report = compose("ui/trade_2_screen.json", moved)
ok(report == "110", "a help button of a pack is replaced where the pack put it")
d = ui_json.loads(out)
panel = d["right_panel@common.root_panel"]
mine = panel["controls"][1]["my_help@trade2.livereroll_button"]
ok(panel["size"] == [220, 200] and mine["size"] == [30, "10% + 2px"] and mine["$button_content"] == "trade2.livereroll_icon"
   and mine["$pressed_button_name"] == "button.livereroll_trade" and len(mine["bindings"]) == 3, "pack values stay")
ok(names(d["livereroll_overlay"]["controls"])[0] == "livereroll_before@my_pack.extra", "pack overlay stays")
ok("// comment with" in out and "/* the whole right side" in out, "comments stay")

out, report = compose("ui/enchanting_screen.json",
                      '\ufeff{"namespace":"enchanting","enchanting_panel_top_half":{"controls":[]}}')
ok(report == "100" and len(ui_json.loads(out)["enchanting_panel_top_half"]["controls"]) == 1, "empty controls list")

row = '{"namespace":"enchanting","enchanting_panel_top_half":{"type":"stack_panel","controls":[{"a":{}}]}}'
ok(compose("ui/enchanting_screen.json", row)[0] is None, "nothing is pushed into a row of a pack")

out, report = compose("ui/enchanting_screen.json", '{"namespace":"enchanting","my_words":{"type":"label","text":"#runes",'
                      '"font_type":"rune","font_scale_factor":0.9,"offset":[1,2]}}')
ok(report == "001" and ui_json.loads(out)["my_words"] == {
    "type": "label", "text": "#runes", "font_type": "default", "font_scale_factor": 0.9, "offset": [1, 2]},
   "a pack's own enchantment text becomes readable and keeps its scale and place")

colours = '{"namespace":"trade2","right_panel@common.root_panel":{"layer":4},"tier_label":{"color":[1,0,0]}}'
ok(compose("ui/trade_2_screen.json", colours)[0] is None, "a partial override keeps the vanilla button")
ok(compose("ui/trade_2_screen.json", '{"namespace":"other","trade_screen":{}}')[0] is None, "other namespace")
out, report = compose("ui/enchanting_screen.json", '{"namespace":"enchanting","enchanting_screen@common.inventory_screen_common":{}}')
ok(report == "010" and ui_json.loads(out), "a screen without the known panel still gets the free button")

for broken in ("", "{", "[]", "null", '{"namespace":"trade2","trade_screen":{"controls":[{"a":{}}', '{"namespace":"trade2',
               '{"namespace":"trade2","trade_screen":[1]}', '{"namespace":"trade2","a@b":{"$pressed_button_name":["button.help"]}}',
               '{"a":/* never closed', "{" * 500, '{"namespace":"trade2","trade_screen":{"controls":[' + "[" * 400):
    ok(compose("ui/trade_2_screen.json", broken)[0] is None, "damaged file is left alone: " + broken[:30])
text = (ui / "trade_2_screen.json").read_text(encoding="utf-8")
for cut in range(0, len(text), 997):
    out, _ = compose("ui/trade_2_screen.json", text[:cut])  # must not crash or loop
print(f"layouts: {checks} checks passed")
