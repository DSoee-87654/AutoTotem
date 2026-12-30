"""Works out where everything is on Mojang's four layouts and checks that the button touches nothing.

usage: layout_check.py <compose program> <resource_pack/ui folder> [picture folder]

A small model of the game's layout rules: sizes (%, px, %c, %cm, fill, default), anchors, offsets, stack
panels, grids, inheritance, $variables and "ignored". Text is estimated at 6 pixels a letter. It is a
model, not the game: a real screen can differ by a pixel.
"""
import copy
import pathlib
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
from ui_json import loads  # noqa: E402

ANCHOR = {"top_left": (0, 0), "top_middle": (.5, 0), "top_right": (1, 0), "left_middle": (0, .5), "center": (.5, .5),
          "right_middle": (1, .5), "bottom_left": (0, 1), "bottom_middle": (.5, 1), "bottom_right": (1, 1)}


class Ui:
    def __init__(self, folder, replace):
        self.all = {}
        for f in sorted(folder.glob("*.json")):
            if f.name.startswith("_"):
                continue
            d = loads(replace.get(f.name) or f.read_text("utf-8-sig"))
            space = d.pop("namespace", f.stem) if isinstance(d, dict) else None
            for k, v in (d.items() if space else ()):
                name, _, base = k.partition("@")
                self.all.setdefault(space, {})[name] = (space, base, v)

    def expand(self, space, key, body, scope, depth=0):
        """Merged properties of an element, and the variables its children see."""
        name, _, base = key.partition("@")
        chain, at = [(space, body)], (space, base)
        while at[1] and len(chain) < 12:
            ref = at[1]
            if ref.startswith("$"):
                ref = scope.get(ref, self.lookup(chain, ref))
                if not isinstance(ref, str):
                    break
            s, _, n = ref.rpartition(".")
            entry = self.all.get(s or at[0], {}).get(n)
            if not entry:
                break
            chain.append((entry[0], entry[2]))
            at = (entry[0], entry[1])
        props, variables, owner = {}, dict(scope), space
        for s, b in reversed(chain):
            for k, v in b.items():
                if k.startswith("$"):
                    n, _, default = k.partition("|")
                    if not default or n not in variables:
                        variables[n] = v
                elif k == "variables":
                    for case in v if isinstance(v, list) else [v]:
                        if self.truth(case.get("requires", True), variables):
                            variables.update({x.partition("|")[0]: y for x, y in case.items() if x[0] == "$"})
                else:
                    if k == "controls":
                        owner = s
                    props[k] = v
        # what the outside sets wins over what an inner definition set
        for k, v in scope.items():
            if not any(k in b for _, b in chain):
                variables[k] = v
        return name, props, variables, owner

    @staticmethod
    def lookup(chain, name):
        for _, b in chain:
            for k in (name, name + "|default"):
                if k in b:
                    return b[k]
        return None

    def value(self, v, variables):
        for _ in range(6):
            if isinstance(v, str) and v.startswith("$") and " " not in v:
                v = variables.get(v)
        if isinstance(v, list):
            return [self.value(x, variables) for x in v]
        return v

    def truth(self, v, variables):
        v = self.value(v, variables)
        if isinstance(v, str):
            t = re.sub(r"\$\w+", lambda m: repr(self.value(m[0], variables)), v)
            t = re.sub(r"\band\b|\bor\b|\bnot\b", lambda m: f" {m[0]} ", t).replace("=", "==")
            try:
                return bool(eval(t, {"__builtins__": {}}))
            except Exception:
                return False
        return bool(v)


class Box:
    def __init__(self, ui, space, key, body, scope, depth=0):
        self.name, self.p, self.vars, owner = ui.expand(space, key, body, scope)
        self.ui, self.kids, self.rect = ui, [], None
        self.type = self.get("type", "panel")
        self.ignored = ui.truth(self.p.get("ignored", False), self.vars)
        if depth > 24 or self.ignored or self.type in ("factory", "selection_wheel"):
            return
        controls = self.get("controls", []) or []
        if self.type == "grid":
            template, dims = self.get("grid_item_template"), self.get("grid_dimensions")
            if template and dims:
                controls = [{f"cell_{i}@{template}": {}} for i in range(int(dims[0]) * int(dims[1]))]
        for item in controls:
            for k, b in item.items():
                kid = Box(ui, owner, k, b, self.vars, depth + 1)
                if not kid.ignored:
                    self.kids.append(kid)
        if self.type == "button" or self.type == "toggle":  # one state is on screen at a time
            shown = self.get("default_control") or self.get("unchecked_control") or "default"
            self.kids = [k for k in self.kids if k.name == shown] or self.kids[:1]

    def get(self, name, default=None):
        v = self.ui.value(self.p.get(name, default), self.vars)
        return default if v is None else v

    def text_width(self):
        return 6 * len(TEXTS.get(self.get("text", ""), "x" * 16))

    def measure(self, axis, parent, spec=None):
        """Size on one axis; None for 'fill'."""
        size = self.get("size", ["default", "default"])
        if isinstance(size, (int, float, str)):
            size = [size, size]
        spec = size[axis] if spec is None else spec
        if isinstance(spec, (int, float)):
            return float(spec)
        if spec == "fill":
            return None
        if spec == "default":
            if self.type == "label":
                return (self.text_width(), 10)[axis]
            if self.type in ("grid", "image"):
                return parent
            spec = "100%"
        total = 0.0
        for sign, number, unit in re.findall(r"([+-]?)\s*([\d.]+)\s*(%cm|%sm|%c|%x|%y|%|px|)", spec):
            n = float(number) * (-1 if sign == "-" else 1)
            if unit in ("%c", "%cm"):
                sizes = [k.measure(axis, 0) or 0 for k in self.kids]
                along = self.type == "stack_panel" and axis == self.axis()
                n *= (max(sizes, default=0) if unit == "%cm" or not along else sum(sizes)) / 100
            elif unit.startswith("%"):
                n *= parent / 100
            total += n
        for limit, pick in (("min_size", max), ("max_size", min)):
            v = self.get(limit)
            if isinstance(v, list) and v[axis] != spec and v[axis] != "default":
                total = pick(total, self.measure(axis, parent, v[axis]) or total)
        return total

    def axis(self):
        return 0 if self.get("orientation", "vertical") == "horizontal" else 1

    def place(self, x, y, w, h):
        self.rect = (x, y, x + w, y + h)
        if self.type == "stack_panel":
            a = self.axis()
            sizes = [[k.measure(0, w), k.measure(1, h)] for k in self.kids]
            rest = (w, h)[a] - sum(s[a] or 0 for s in sizes)
            fills = sum(s[a] is None for s in sizes) or 1
            at = 0
            for k, s in zip(self.kids, sizes):
                s[a] = max(rest, 0) / fills if s[a] is None else s[a]
                s[1 - a] = (w, h)[1 - a] if s[1 - a] is None else s[1 - a]
                if k.get("inherit_max_sibling_height") and a == 0:
                    s[1] = max([z[1] or 0 for z in sizes])
                other = ((w, h)[1 - a] - s[1 - a]) * ANCHOR.get(k.get("anchor_from", "top_left"), (0, 0))[1 - a]
                dx, dy = k.shift(s[0], s[1])
                k.place(*((x + at + dx, y + other + dy) if a == 0 else (x + other + dx, y + at + dy)), *s)
                at += s[a]
            return
        if self.type == "grid" and self.kids:
            cols = int(self.get("grid_dimensions", [1, 1])[0])
            for i, k in enumerate(self.kids):
                cw, ch = k.measure(0, w), k.measure(1, h)
                k.place(x + i % cols * cw, y + i // cols * ch, cw, ch)
            return
        for k in self.kids:
            kw, kh = k.measure(0, w), k.measure(1, h)
            kw, kh = w if kw is None else kw, h if kh is None else kh
            f, t = ANCHOR[k.get("anchor_from", "center")], ANCHOR[k.get("anchor_to", "center")]
            dx, dy = k.shift(w, h)
            k.place(x + f[0] * w - t[0] * kw + dx, y + f[1] * h - t[1] * kh + dy, kw, kh)

    def shift(self, w, h):
        out = []
        for v, whole in zip(self.get("offset", [0, 0]), (w, h)):
            if isinstance(v, str):
                v = sum(float(n) * (-1 if s == "-" else 1) * (whole / 100 if u == "%" else 1)
                        for s, n, u in re.findall(r"([+-]?)\s*([\d.]+)\s*(%|px|)", v))
            out.append(v)
        return out

    def walk(self, path=""):
        path = f"{path}/{self.name}"
        yield path, self
        for k in self.kids:
            yield from k.walk(path)


# Longest official title of each window, so a long language does not run into the button.
TEXTS = {"#name_label": "Journeyman Weaponsmith", "Level": "Level", "#text": "Level 100", "container.enchant": "Enchanting table"}

# Layout, screen element that holds the window, interface sizes to try (GUI pixels), variables of the platform.
SCREENS = [
    ("enchanting_screen.json", "enchanting", "enchanting_panel", [(320, 210), (427, 240), (640, 288)], False),
    ("enchanting_screen_pocket.json", "enchanting_pocket", "enchanting_panel", [(320, 210), (427, 240), (640, 288)], True),
    ("trade_2_screen.json", "trade2", "screen_panel", [(427, 240), (640, 288)], False),
    ("trade_2_screen_pocket.json", "trade2_pocket", "screen_panel", [(320, 210), (427, 240), (640, 288)], True),
]
# The game itself lets the "?" button share its border with the Trade button.
MOJANGS_NEIGHBOURS = re.compile("how_to_play_button|trade_button_holder")
# Frames around a slot that is selected; they stick out over neighbouring slots too.
SELECTION = ("item_selected_image", "bundle_selected_item_frame")
FOLLOWS_FINGER = ("flying_item_renderer", "inventory_take_progress_icon_button", "hold_icon")
SOLID = ("label", "button", "toggle", "custom", "slider", "edit_box")


def overlap(a, b):
    return min(a[2], b[2]) - max(a[0], b[0]) > 0.5 and min(a[3], b[3]) - max(a[1], b[1]) > 0.5


def main():
    compose, folder = sys.argv[1], pathlib.Path(sys.argv[2])
    pictures = pathlib.Path(sys.argv[3]) if len(sys.argv) > 3 else None
    changed = {}
    for f, *_ in SCREENS:
        run = subprocess.run([compose, "ui/" + f, str(folder / f)], capture_output=True)
        if run.returncode == 0:  # 3: nothing to change
            changed[f] = run.stdout.decode()
    ui = Ui(folder, changed)
    failed = checks = 0
    for f, space, root, sizes, pocket in SCREENS:
        for size in sizes:
            scope = {"$desktop_screen": not pocket, "$pocket_screen": pocket, "$win10_edition": not pocket, "$touch": pocket,
                     "$mouse": not pocket, "$gamepad": False, "$is_ps4": False, "$container_title": "container.enchant",
                     "$screen_width": size[0]}
            entry = ui.all[space][root]
            top = Box(ui, entry[0], root + ("@" + entry[1] if entry[1] else ""), copy.deepcopy(entry[2]), scope)
            top.place(0, 0, *size)
            boxes = list(top.walk())
            replaced = space.startswith("trade")  # the reroll button takes the place of the "?" button
            mine = [b for p, b in boxes if b.name == ("how_to_play_button" if replaced else "livereroll_place")]
            assert len(mine) == 1, f"{f}: button not found"
            if replaced:
                assert mine[0].get("$pressed_button_name", mine[0].vars.get("$pressed_button_name")) == "button.livereroll_trade"
                r = mine[0].rect
            else:
                x, y = mine[0].rect[:2]
                w, h = map(int, re.search(r'"livereroll_inside".*?#livereroll_size_(\d+)".*?#livereroll_size_(\d+)"',
                                          changed[f], re.S).groups())
                r = (x - w / 2, y - h / 2, x + w / 2, y + h / 2)
                if not pocket:  # exactly as wide as the two slots, right below them
                    slots = [b.rect for p, b in boxes if b.name in ("item_grid", "lapis_grid")]
                    checks += 1
                    failed += r[0] != slots[0][0] or r[2] != slots[1][2] or not 0 <= r[1] - slots[0][3] <= 2
            hits = [(p, b.rect) for p, b in boxes
                    if b.rect and "livereroll" not in p and not (replaced and MOJANGS_NEIGHBOURS.search(p)) and overlap(r, b.rect)
                    and b.name not in FOLLOWS_FINGER + SELECTION
                    and (b.type in SOLID or (b.type == "image" and max(b.rect[2] - b.rect[0], b.rect[3] - b.rect[1]) < 60)
                         or b.name == "indent")]
            inside = 0 <= r[0] and 0 <= r[1] and r[2] <= size[0] and r[3] <= size[1]
            checks += 2
            print(f"{f} {size[0]}x{size[1]}: button {tuple(round(v, 1) for v in r)}")
            for p, q in hits:
                print("   TOUCHES", p, tuple(round(v, 1) for v in q))
            failed += bool(hits) + (not inside)
            if pictures:
                draw(pictures / f"{f[:-5]}_{size[0]}x{size[1]}.png", size, boxes, r)
    print(f"layout: {checks} checks, {failed} failed")
    sys.exit(bool(failed))


def draw(path, size, boxes, button):
    from PIL import Image, ImageDraw
    k = 4
    im = Image.new("RGB", (size[0] * k, size[1] * k), (30, 30, 34))
    d = ImageDraw.Draw(im)
    colours = {"label": (240, 220, 120), "button": (120, 190, 255), "toggle": (120, 230, 160), "image": (110, 110, 120),
               "custom": (230, 150, 230)}
    for p, b in boxes:
        if b.rect and b.type in colours and "livereroll" not in p and b.rect[2] > b.rect[0] and b.rect[3] > b.rect[1]:
            d.rectangle([v * k for v in b.rect], outline=colours[b.type])
    d.rectangle([v * k for v in button], fill=(230, 70, 60))
    path.parent.mkdir(parents=True, exist_ok=True)
    im.save(path)


if __name__ == "__main__":
    main()
