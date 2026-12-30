#!/usr/bin/env python3
"""Writes config/config.json and config/config.schema.json (the launcher's file editor reads both).

usage: make_config.py [--check]

The defaults and limits are the ones of src/core/Config.*; the unit test reads the written file back.
"""
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def switch(default, text):
    return {"type": "boolean", "default": default, "description": text}


def number(default, low, high, text):
    return {"type": "integer", "default": default, "minimum": low, "maximum": high, "description": text}


settings = {
    "layout": number(2, 1, 2, "Version of the button places. Leave it."),
    "enabled": switch(True, "The whole mod."),
    "wandering_trader": switch(True, "Reroll wandering traders too."),
    "keep_trades": switch(False, "Keep used offers and, once a villager has traded, those of the levels it has reached."),
    "mix_trades": switch(True, "Where a villager's own list has only one choice, take a trade of another villager."),
    "luck": number(10, 0, 100, "Chance in percent for every new offer to sell something strong for a single item."),
    "tooltip": switch(True, "Text next to a mouse or controller pointer."),
    "hotkey": number(0, 0, 1000, "Android key code of the reroll key. 0 is no key."),
}


def fine(default, low, high, text):
    return {"type": "number", "default": default, "minimum": low, "maximum": high, "multipleOf": 0.01, "description": text}


for name, what in (("enchanting", "enchantment"), ("trading", "trade")):
    trading = name == "trading"
    settings |= {
        f"{name}.enabled": switch(True, f"Allow {what} rerolls."),
        f"{name}.button": switch(True, "Show the button."),
        f"{name}.placement": {"type": "string", "enum": ["inside", "free"], "default": "inside",
                              "description": ("In place of the ? button" if trading else "Next to the offers") +
                              ", or anywhere on the screen."},
    }
    if not trading:
        settings |= {
            f"{name}.nudge_x": fine(0.0, -5, 5, "Next to the offers: move left or right."),
            f"{name}.nudge_y": fine(0.0, -5, 5, "Next to the offers: move up or down."),
        }
    settings |= {
        f"{name}.place_x": fine(9.2, 0, 10, "Free place: 0 is the left edge of the safe area, 10 the right edge."),
        f"{name}.place_y": fine(5.0, 0, 10, "Free place: 0 is the top edge of the safe area, 10 the bottom edge."),
        f"{name}.size": number(100, 60, 250, "Button size in percent." + (" Free place only." if trading else "")),
        f"{name}.cost": number(0, 0, 10, "Experience levels per reroll. Creative never pays."),
    }
schema = {"$schema": "http://json-schema.org/draft-07/schema#", "title": "LiveReroll", "type": "object",
          "additionalProperties": False, "properties": settings}



def written(value):  # as the mod writes it
    return f"{value:.2f}" if isinstance(value, float) else json.dumps(value)


rows = ",\n".join(f'  "{k}": {written(v["default"])}' for k, v in settings.items())
files = {"config.json": "{\n" + rows + "\n}\n",
         "config.schema.json": json.dumps(schema, indent=2) + "\n"}
for name, text in files.items():
    path = ROOT / "config" / name
    if "--check" in sys.argv:
        if path.read_text() != text:
            sys.exit(f"{path} is out of date, run tools/make_config.py")
    else:
        path.parent.mkdir(exist_ok=True)
        path.write_text(text)
