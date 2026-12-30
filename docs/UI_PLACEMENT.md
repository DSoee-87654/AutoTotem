# Where the button is, and which layouts work

`src/core/UiComposer.cpp` changes the text of the layout files while the game reads them. Files on disk and
everything not named here stay as they are; `tests/test_layouts.py` proves that.

| Layout | Change |
|---|---|
| `enchanting_screen.json` | button in `enchanting_panel_top_half` under the two slots, 38 x 10 px, as wide as both; free button; letters |
| `enchanting_screen_pocket.json` | button in `enchanting_book_panel`, 14 px from the right edge, 24 px large; letters |
| `trade_2_screen.json` | the button that sends `button.help` becomes the reroll button, same place and size; free button |
| `trade_2_screen_pocket.json` | none in Mojang's file, it uses the button above; a pack's own help button is replaced |

- **Letters:** `"font_type": "rune"` becomes `"default"`. The offer text gets the scale 0.6 so that two lines with
  several enchantments fit; a pack's own scale stays.
- **Flat button:** the picture is as high as the button allows and keeps its shape (`128%y`). The frame the game draws
  around a selected slot reaches 1.5 px into the button.
- **Free place:** 0 to 10 runs from edge to edge of the game's safe area. Near an edge the button is pushed inwards
  by up to half its size, so it touches the edge and never leaves the area.

`tests/layout_check.py` works out all rectangles at 320x210, 427x240 and 640x288 interface pixels (the classic
trading window from 427x240) and checks that the button touches no text, slot, button or offer. The "?" place
shares one pixel of border with the Trade button, as in the game. It is a model of the layout rules, not the game.

## Compatibility

| Layout | Result |
|---|---|
| Mojang's classic and touch layouts | Checked with the files of bedrock-samples 1.26.70.3 |
| Pack that changes colours, pictures or single values | Keeps the vanilla place |
| Pack that moves or rebuilds the enchanting panel | The button moves with the panel. It may cover something the pack put there; move it or use the free place |
| Pack that moves its "?" trading button | The reroll button is where the pack put the "?" |
| Pack without a "?" trading button | No button there. Use the free place |
| Pack whose host panel arranges its children in a row or grid | No button inside, so nothing is pushed aside. Use the free place |
| Pack without the host panel, or with a damaged file | File left alone. Use the free place |
| Pack that replaces the screen element itself | No place known; the reroll key still works |
| New-style trading window (optional in the game) | Not supported; the status line says so |

No third-party interface pack was tried on a phone.
