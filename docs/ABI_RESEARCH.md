# How the game does it (Minecraft 1.26.71.1, arm64)

Library: build id `fe42af0577971740c92ff18cd32978ef4287d824`, SHA-256
`7ae9279191234d091f3c987ecb08014c45ee220e2bd735f3a63bae28c0e8d329`. It has almost no type names, so names
here are ours or LeviLamina's. All addresses with patterns and evidence are in `ABI_TABLE.md`, which
`tools/generate_bindings.py` writes and checks against the library.

## Enchanting

The player holds a seed (+0xaf0). `recalculateOptions` on the server's window model builds the three offers
from seed, item and bookshelves, stores them at +0x140 (0x78 bytes each) and sends them to the client. A
reroll sets a new random seed and calls that function. If no usable offer results, the old seed is put back
and the offers are worked out again.

## Trading

Offers live in `EconomyTradeableComponent` (component id `0xed58c0e2`): list at +0x20, table path +0x40.
`_generateTrades` builds a full list from the merchant's table when the list is empty. A reroll lets it build
a new one. With the same rows as before, the rows trade places in the old list; otherwise the new list takes over
and kept offers move to a row of their level. The rest is destroyed. The result goes out as the same
`UpdateTradePacket` the game uses on opening. The client handler would also open the window again, so that one
call is held back for that one packet.

- **Other villagers' trades:** the table path (+0x40) is exchanged for one call of `_generateTrades`, then it and the
  path of the last table (+0x80) are put back. Only villagers with a table under `trading/economy_trades/` do this.
- **Lucky trades:** the item is described the way a saved chest holds it (`Name`, `Count`, `Damage`, `tag.ench` with
  `id` and `lvl`) and built with `ItemInstance::fromTag`. Names the game does not know are skipped. An offer that
  sells an item outside the `minecraft` namespace keeps it half of the time. The price is one piece of the first
  item asked for; second item, demand and uses are cleared.
- **Old window:** `ServerPlayer::openTrading` picks the window by a flag of the trader's definition (component +0x58).
  The mod sets it on the server and repeats the decision in `LocalPlayer::openTrading`.

| Recipe field (0x1b0 bytes) | Offset |
|---|---|
| first item, second item, result | 0, 0x80, 0x100 |
| level, uses, most uses | 0x180, 0x184, 0x188 |
| demand, network id | 0x194, 0x1a8 |

## Open levels

Every lock in the trading window compares an offer's level with `getTradeTier` of the window's model
(`0xfa567d0`). The mod answers with the highest level in the list there while the world runs in this process and belongs to the player
in front of the screen (`Authority::hosts`). The villager's own data is not touched. The title's getter
(`0x9bc6c04`) still gets the real level. The getter of `#tier_visible` hides levels beyond the next one; it now
always answers yes. In a world that runs somewhere else only that listing changes.

## Enchantment names

An offer holds its complete list of enchantments (+0x08) and the random words (+0x58). The getter of `#runes`
returned the words. It now returns the names from `ItemEnchants::getEnchantNames` (`0xfd48978`), which the game
uses for its own hint, in the game's language.

## Who may reroll

The server player's own tick (`ServerPlayer::normalTick`) proves that the world runs in this process. The
mod notes the players it sees there. A reroll needs the local player's id among them, no second player, and
a tick within the last moments. On a remote server that tick never runs, so everything stays off. Taps are
only queued by the interface; the change happens in the server's tick, where the window, merchant and
rules are checked again. Taps older than three seconds, or from a closed window, are dropped.

## Screens

Buttons and bindings are addressed by the 32-bit FNV-1a hash of their name. The mod registers its button and
14 bindings on the enchanting and trading controllers, right after the game's own constructors.
