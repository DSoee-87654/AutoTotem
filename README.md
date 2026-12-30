# LiveReroll 1.2.0

New enchantments and new trades with one tap, inside the window that is already open. A native mod for
Minecraft Bedrock **1.26.71.1** (arm64) in LeviLauncher **1.7.8**. No packs, no commands, no experiments.

Version 1.0.0 starts on a phone and shows its trading button there. **What is new since then has not been
confirmed on a phone yet.** What was checked, and how, is in `docs/TEST_REPORT.md`. Try it in a copy of a world
first.

## New in 1.2.0

- **Lucky trades:** every new offer has a chance (10 %, setting "Lucky trades") to sell something strong or useful,
  such as enchanted diamond or netherite gear, an elytra, a totem or Mending, for one piece of what the merchant asked
  for. Villagers and wandering traders alike.
- **Level 1 to 5:** a reroll changes every offer, used ones too. Where a villager's own list has only one choice, a
  random trade of the same level comes from another villager. Both can be changed in the settings.
- **Enchanting button** under the two slots, exactly as wide as both.
- **Traders of add-ons:** any number of offers and levels, own items and own currency. Traders made for the old
  trading window open in the new one, so they have the button.

## New in 1.1.0

- The reroll button takes the place of the "?" button in the trading window. It only moves when you choose the
  free place.
- Every villager level is open for trading in your own world. The villager keeps its level and experience.
- The enchanting table names the enchantments instead of the strange letters.
- Position sliders in steps of 0.01. The free place reaches every edge of the screen's safe area.

## Install

1. Import `LiveReroll_1.2.0.levipack` in LeviLauncher for your 1.26.71.1 version and switch it on.
2. Start the game, open the Levi Mod Menu and look at **LiveReroll > Status**. It should say that all game
   functions were found.
3. Open an enchanting table with an item in it, or a trading window.

If you import only the `.so`, the mod makes its own settings file.

## Use

- **Enchanting table:** put in an item that can be enchanted and tap the round arrow. The game makes a new
  enchantment seed and works out the three offers again.
- **Villager or wandering trader:** tap the arrow beside the Trade button. The game rolls new offers from
  that merchant's own trade table.
- "Keep used trades" (off) keeps used offers and, once a villager has traded, those of the levels it has reached.
- A reroll is free and has no waiting time. A price in experience levels can be set.

Everything is in the Levi Mod Menu under **LiveReroll**: each window on or off, place, position and size of
the button, price, a key for keyboard or controller, and a status line that says why a button is locked.
Settings are saved in the mod's `config/config.json`.

### Interface packs

The button is added to the layout the active pack provides, while the game loads it. The pack's files stay
as they are. If a pack has no known place for it, choose "Free place on the screen". See
`docs/UI_PLACEMENT.md`.

## Limits

- Rerolls: only your own offline world, while you are alone in it. On servers, Realms and in shared worlds the
  button is hidden, and the action itself is refused as well.
- Open levels: only worlds that run on your device. On servers and Realms the window lists every level and its
  offers, but the locks stay, because which trades you have earned there is up to that world.
- Enchantment names work everywhere. The game has them; it only shows one as a hint.
- Only game build 1.26.71.1. On any other build the mod changes nothing and says so in its menu.
- With the game's new-style trading window switched on, there is no trading button, and its title names the
  highest level.
- Traders with the old `minecraft:trade_table` component have no reroll. `minecraft:economy_trade_table` is
  supported. With guests in your world, traders made for the old window open there.
- On touch layouts, whose two slots stand one above the other with no room below, the enchanting button stays
  beside the book.
- The tooltip follows the language of the device. The menu is in English.

## Build

Needs CMake 3.22, Android NDK r28c and Python 3 with numpy.

```sh
python3 tools/build_release.py --ndk $ANDROID_NDK_HOME
```

This downloads the pinned Preloader headers, builds the library, and writes and checks the three release
files in `dist/`.

Tests on a computer (the layouts come from github.com/Mojang/bedrock-samples):

```sh
cmake -S . -B build-host -DLIVEREROLL_UI_DIR=<bedrock-samples>/resource_pack/ui
cmake --build build-host && ctest --test-dir build-host
```

With your own copy of the game library (Python packages `unicorn` and `numpy`):

```sh
python3 tools/generate_bindings.py libminecraftpe.so --check
tests/emulator/build.sh $ANDROID_NDK_HOME $PWD/test.so $PWD/launcher.so
python3 tests/emulator/run.py libminecraftpe.so libc++_shared.so test.so
python3 tests/emulator/package_run.py libminecraftpe.so libc++_shared.so launcher.so dist/libLiveReroll_1.2.0_arm64.so
```

## Licence and credits

Apache License 2.0, see `LICENSE` and `NOTICE.md`.

The idea comes from **Reroll - Enchants and Trades** 1.1.0 for Java Edition by **GMRicker** (all rights
reserved). Inspected file: `reroll_enchants_trades-fabric-26.4-1.1.0.jar`, SHA-256
`448004ecb391612767119cf9a21ee84a1024e3808f8058e5b4c5a9aef8b2ed9b`. Only its metadata and behaviour were
looked at; it was never run, and no code or picture of it is used here. The button uses the game's own
refresh picture. {fmt} 11.2.0 is included under its own licence. Not affiliated with Mojang or Microsoft.
