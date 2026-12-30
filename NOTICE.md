# Notices

LiveReroll, copyright 2026 TheRealBatu, Apache License 2.0 (see `LICENSE`).

- Idea: **Reroll - Enchants and Trades** 1.1.0 for Java Edition by GMRicker, all rights reserved. No code,
  text or picture of it is included.
- **{fmt}** 11.2.0, copyright Victor Zverovich and contributors, MIT licence with exception:
  `third_party/fmt/LICENSE`.
- **Preloader headers** (LiteLDev/preloader-android) carry no licence file, so they are not included.
  `tools/fetch_sdk.sh` downloads the pinned version.
- Minecraft is a trademark of Microsoft. This project is not affiliated with Mojang or Microsoft.

## Changes

- `src/game/Hooks.cpp` was modified: the trading button also works for the host while guests are in the world.
- `src/core/Session.hpp` was modified: a guest's turn no longer drops the host's waiting request.
