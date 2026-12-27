# Home Sweet Home for PS5 (GTA VI)

Brings the Key Lento house back after the fire: interior, furniture, renovations, roof, fence, stairs, and the
workshop underneath. It also makes the house Jason's and Lucia's again, for the bed, the stash and the safehouse icon on
the map. A port of [Home Sweet Home](https://github.com/sjackp/Home-Sweet-Home) by sjackp to
ScriptHook VI on PS5. It is built from version 0.4.0, the last one under the MIT license. Version 0.4.1 is closed
source; its changes are a fix for clashes with other Windows mods and different keyboard shortcuts.

Story mode only, offline.

Status: restoring the house works on a PS5. The bed, stash and map icon are new and not confirmed on a console yet; they
pass the tests here. Keep a separate save before you try them.

## Install

1. Download [`download/homesweethome.elf`](download/homesweethome.elf). In `/data/shvi/mods/`, remove any other `.elf` and
   copy it there. The loader runs one mod.
2. Start GTA VI and load a save from after the fire.
3. Send the ScriptHook VI loader (built and tested against the v15.5 sources).
4. "Key Lento is restored, and yours" appears about three seconds after the save is playable.

## Menu (L1+R3)

- **Key Lento restored**: on or off, at any time. Going back to burned needs you outside the house.
- **Bed, stash and map icon**: on or off. Works only on the game version whose code addresses are known (01.002.001). On
  any other the switch stays off and the house still works.
- **Restore when a save loads**: saved in `/data/shvi/homesweethome/HomeSweetHome.ini`.
- **Save the look of this house**: in an early save, stand inside the house and press Cross. That look is then used.
  A `HomeSweetHome.early.ini` from the PC mod works too: put it in `/data/shvi/homesweethome/`.
- **Use the finished look**: all renovations and furniture.
- **Write a report to the log**: writes the state of every part to `/data/shvi/shvi.log`.

Chapter 1 saves, and saves where the house is not burned, are left alone.

## Bed, stash and map icon

The mod adds Jason and Lucia to the house's owners and switches the house on, the way the game does it itself
(`src/owners.h`). The change lives in memory: every save load starts from the save's own state, and the mod does it again.

- The bed is Jason's only, as on PC.
- The stash is Jason's. Lucia's access is a separate patch in the PC mod and is not in this version.
- If the game moves your parked car because of the new home, the mod puts it back.
- If the game closes within ten seconds of this being switched on, it stays off at the next start, and the menu shows it.

Not in the PS5 version: the optional Chapter 1 activities.

## The finder

`hsh_finder.elf` is a separate payload that found the functions for the above on a console. It is only needed again for a
new game version. Load a story save, send it like the loader, and wait for its message. It only reads the game's memory.
It writes one report, `/data/shvi/hsh_finder.bin`. That file holds pieces of game code: do not publish it.

## Remove

Turn **Key Lento restored** off in the menu, save the game, close it, then delete `homesweethome.elf`. If you skip the
first step, the safehouse icon may stay on the map.

## Build

See `CMakeLists.txt`. Needs ps5-payload-sdk v0.50 and scripthook-vi-ps5, branch `release/v15.5`, with
`vendor/scripthook-vi` at `013488c` (v0.6.0) and the patch in `patches/`. Without the PS5 toolchain file it builds the
tests: the house logic against a simulated game, and the whole mod inside the PS5 runtime with stand-in natives.

## Credits

- PS5 port: [T0PGLitch3r](https://github.com/T0PGLitch3r), with some help from Claude
- Original PC mod: [Home Sweet Home](https://github.com/sjackp/Home-Sweet-Home) by sjackp

## Licenses

House logic, map groups and preset: Home Sweet Home 0.4.0, MIT. ScriptHook VI (runtime, engine, menu): GPL-3.0, which
also covers the built `.elf`. Native names and ids: GTA VI NativeDB, CC BY 4.0. Texts in `licenses/`. No game files.
