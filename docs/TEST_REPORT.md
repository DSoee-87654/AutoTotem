# Test report, 1.2.0, 24 December 2026

**The changes since 1.0.0 were not confirmed on a phone.** Nothing below replaces that. Of 1.0.0 a screenshot shows
the trading window on a phone with the button in place.

| Check | Runs on | Result |
|---|---|---|
| Addresses, table slots and patterns against the game library | computer | 53 functions, 8 tables, 17 slots match |
| Rules, settings, lucky items, queue, texts, component lookup | computer, with memory checks | 561 checks passed |
| Adding the button to layouts, damaged files included | computer, with memory checks | passed |
| Button touches nothing on Mojang's layouts | computer, model of the layout rules | 11 layout sizes passed |
| The mod's arm64 code with the real game library | emulator | 1777 checks passed |
| The packaged library, started, configured and stopped the way the launcher does | emulator | 18 checks passed |
| Package: one export, arm64, 16 KB pages, same library in both files, launcher functions exist in LeviLauncher 1.7.8 | computer | passed |
| Release built again from the source zip | computer | passed, same library |

## What the emulator test covers

Real game code: recognising the library, button and binding registration, enchantment seed, offer lists,
building and reading the trade packet, the locks of the trading window, the enchantment text, writing item
descriptions with their enchantments, table slots.

Stand-ins: the world, players and merchants, the trade table and offer generation, the enchantment
calculation and the translated names of enchantments, items, experience, and the windows themselves.

The package test runs the shipped file itself. The launcher is a stand-in there, there is no storage, and the
status thread is not run.

Cases: one new seed or one new list per tap, two taps in one frame, 100 rerolls in a row for each window
without leftover memory, used and locked rows, both lists equal after each reroll, wandering trader, price,
Creative, no item, failed or throwing trade table, other number of offers, repeated trades, closed windows,
old taps, no server in this process, switched-off mod, free place, valid menu page, window never opened again
by a reroll but still by you; every level open in the own world and the title still right, the game's own locks
elsewhere and when switched off; names for one, several and no enchantments; positions at both edges; settings of
older versions; 360 lucky offers with price, stock and enchantments; one-choice tables with and without other
villagers; lists that grow and shrink; an add-on currency; traders made for the old window.

## Still open, needs a phone

How well long lists of enchantments fit, buying offers of higher levels, the game building every lucky item, real add-ons, look and feel of the button, real trade tables, saving and loading after a reroll, real servers and Realms,
interface packs, controller focus, other mods running at the same time.
