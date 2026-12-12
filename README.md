# Manual Weapon Draw (DAOManualDraw)

A [DAOLib](https://github.com/Whocares66-Dev/DAOLib) plugin for Dragon Age: Origins that adds a key (Z by
default, rebindable in Options > Controls) to draw or sheathe the controlled character's weapons, and keeps
them drawn out of combat, after a fight, through menus, dialogues, weapon-set switches and saved games.

## How it works

The creature's combat data holds its template's `WeaponsDrawn` flag (the one guards use to always carry a
drawn weapon). With it set, the engine does not sheathe on leaving combat or when the creature stands idle.
The plugin sets or clears it, queues the game's own `CommandUnsheatheWeapons` / `CommandSheatheWeapons`, and
calls `CCCreature::RecheckWeaponsDrawn` (address library ID 14606) to put the weapons back in hand after the
model is rebuilt. The flags are saved with DAOLib's per-save plugin data. See the comments in `src/Main.cpp`
(in Spanish) and DAOLib's `dev/ANIMATION.md`.

## Building

Needs Visual Studio with the C++ workload (its bundled vcpkg is used) and a DAOLib source tree.

1. Put DAOLib next to this folder as `..\DAOLib`, or set `DAOLIB_DIR` to its path.
2. Run `build.cmd`. The DLL is written to `build\release\daolib\plugins\DAOManualDraw\`.

## License

GPLv3 (see `LICENSE`); third-party notices in `THIRD_PARTY_NOTICES.txt`.
