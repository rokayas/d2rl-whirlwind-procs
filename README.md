# Whirlwind Procs

A plugin for [D2RLoader](https://d2rloader.net) (Diablo II: Resurrected).

"Chance to cast on attack" and "chance to cast on striking" effects on your gear also fire during Whirlwind. With the Rift runeword, for example, a Whirlwind hit can cast Rift's Tornado and its Frozen Orb.

"Chance to cast on kill" effects go through the same handler in the game's code, so by the code they should fire during Whirlwind too; that has not yet been watched in play.

**This changes a game rule in the player's favour: a Whirlwind character gets stronger.**

## Why they did not fire before

From reading the game's code: the game does roll every such chance for every Whirlwind hit. But when a roll succeeds, the routine that casts the skill first checks whether the character is "uninterruptable", and casts nothing if it is. Whirlwind keeps its user uninterruptable from the start of the spin to its end, so every roll won during Whirlwind was thrown away. (Curses such as Amplify Damage or Decrepify were the exception: the game has the target cast those on itself.)

## What it changes, and what it leaves alone

The plugin hooks the game's two cast routines (a cast at a target and a cast at a place). It changes exactly one case: the cast comes from the game's on-attack / on-striking handler (by the game's code, on-kill chances use the same handler) as the attacker's own cast, and the attacker is uninterruptable because it is in Whirlwind's own state. In that case the plugin does the routines' remaining steps itself, without the uninterruptable check: it runs the skill's item effect and tells the players' games what was cast, as the game's routine would.

Everything else goes to the game's routines untouched:

- procs outside Whirlwind;
- "when struck", on-death and on-level-up procs (they stay off during Whirlwind, as before);
- other uninterruptable skills, such as Leap or Charge;
- chances, skill levels and damage: they are the game's own. Nothing in the game's tables is changed.

## How often it procs

As often as the game rolls: once per Whirlwind hit and chance. More attack speed means more hits, and so more rolls.

One example from testing with an earlier build: a level 99 barbarian with Rift in a Colossus Voulge hit about twice a second while whirling, which works out at roughly one Frozen Orb every three seconds.

## Multiplayer

The plugin works where the game's rules run: in single player, and on the host of a TCP/IP game. A player who joins needs nothing for it; the casts happen in the host's game. When you join someone else's game, the host's rules apply. D2RLoader records plugins of this kind (Server role) in each character's plugin history.

## Tested with

- Diablo II: Resurrected 3.4.95041 (Steam) with D2RLoader 1.4.1-beta and 1.4.0-beta, single player: version 1.0.1 in normal play with a Whirlwind barbarian. Gear procs fired during Whirlwind.
- An earlier build, tested on 2026-11-28 with the Rift runeword: Tornado and Frozen Orb were cast during the spins.
- The cases the plugin leaves alone (other events, other uninterruptable skills, casters not in Whirlwind) are checked in the offline test on a made-up game, not watched in play.
- Not tested: TCP/IP games (hosting or joining), D2RLoader 1.3.1-beta with this version, and "on kill" procs during Whirlwind.

At every start the plugin looks up each game routine it uses by its bytes and cross-checks them (both cast routines must test the same state with the same routine, run the same effect routine, and be the ones the handler calls). If anything differs, for example after a game or loader update, it changes nothing and says so in its log.

## Install

With the game closed, copy `d2rl-whirlwind-procs.dll` into `d2rloader\plugins` in your game folder, or install it from the D2RLoader hub. Start the game through D2RLoader. There is no settings file.

- **Remove:** with the game closed, delete `d2rloader\plugins\d2rl-whirlwind-procs.dll`.
- **A problem?** Please open an issue at https://github.com/rokayas/d2rl-whirlwind-procs/issues and attach `d2rloader\logs\whirlwind-procs.log` from the start where it happened, before you start the game again.

## The log

`d2rloader\logs\whirlwind-procs.log`. The loader starts it afresh at every start.

- `Ready: ...` at start, when everything was found and hooked.
- `Whirlwind's own state is state ... in this game's tables` the first time a proc comes up during Whirlwind.
- `Cast during Whirlwind: skill S, level L, ...` for the first twelve casts of a session, then for every 250th. Skill numbers are the rows of the game's Skills table: Tornado is 245, Frozen Orb 64.
- `A roll won during Whirlwind came to nothing: ...` when the game's effect routine cast nothing (the first six times).
- `Not found the way expected in this game build: ...` or `The loader did not put the hook ...`: the plugin changed nothing, and why.

## How it works

The plugin installs its two hooks through the loader's hook service. The on-attack / on-striking handler is the only caller that gives the cast routines 1 as their last argument; every other caller gives 0. That argument decides, not the caller's address: under D2RLoader the handler's cast is called from the loader's own core.

D2RLoader 1.4.0-beta and 1.4.1-beta put their own routine, SetupItemSkill in D2RCore.dll, in the place of the game's item skill effect routine; it hands everything on to the game's routine and gives back its answer. The plugin accepts it only in exactly that form (a jump in the loader's section of the game image to the routine D2RCore.dll exports under that name) and calls it the way the cast routines do. Under D2RLoader 1.3.1-beta the effect routine is still the game's own.

The details, with the game's addresses, are at the top of `src/whirlwind-procs.cpp`.

## Build from source

You need [w64devkit](https://github.com/skeeto/w64devkit) (MinGW-w64 GCC). Version 1.0.1 was built with w64devkit 2.11.0 (GCC 16.2.0).

```powershell
.\build.ps1 -Compiler "C:\path\to\w64devkit\bin"
```

The result is `build\d2rl-whirlwind-procs.dll`. The same sources and compiler give the same file byte for byte. For 1.0.1 its SHA-256 is:

```
7DB833965812F1E570995142F5CA2FC99501DE9683FC514001D76B2CD6E4AF62
```

`tests\test_bind.cpp` is an offline test that needs no running game. It runs the plugin's search on a copy of the game's memory image, which is not part of this repository, and the two hooks' decisions on a made-up game. How to build and run it is described at the top of the file.

## Licence

MIT, see [LICENSE](LICENSE). The headers in `sdk/` are the D2RLoader plugin SDK (SDK 0.3.0, plugin ABI 4), also MIT, see `sdk/LICENSE`.

This is a fan-made plugin. It is not affiliated with or endorsed by Blizzard Entertainment or the D2RLoader project.
