> **Moved:** development continues in the consolidated monorepo [atatotata/kerosene-addons](https://github.com/atatotata/kerosene-addons) under `addons/bodyguards-plus/`. This repository is archived; it is kept so existing releases and links keep working.

# Bodyguards+

Bodyguards+ is a standalone bodyguard squad addon for **stock Kerosene v0.13.1-alpha**. It hires, tasks and persists
its own guards, and it is a Kerosene addon (addon ABI 1.2, no World API). It does not patch or hook core Kerosene, so
it keeps working across new alphas as long as the addon API does.

> **Untested pre-release.** This is v0.1.8 and has not been tested in game yet. It may crash, misbehave, or fail to
> spawn guards. Back up your Kerosene and save setup first, keep `mods\ViceHook.log` open, and expect to use the
> Diagnostics kill switch. Treat it as a preview, not a finished feature.

## Requirements

- **Kerosene 0.13.1 or later recommended** (addon ABI **1.2**; the addon checks it and refuses to load on an older ABI). Init requires the full-size API table, so ViceHook `spawnPed` is only a defensive fallback for a table without `spawn_ped`.
- **ViceHook**, the script hook Kerosene runs on. It comes with Kerosene; you do not install it separately to use the
  addon.
- The game build this is made against: **GTA VI Xbox Series 1.0.2.1**, PE timestamp **1794606036**. Some combat data
  (weapon/ability/movement ids) is hardcoded for this build; on another build the addon degrades gracefully rather
  than guessing. Running it under VIctory, offline, story mode.

## Install

1. Make sure stock Kerosene 0.13.1 or later is installed and working.
2. Unzip `kerosene-bodyguards-plus-v0.1.8.zip` **into the game folder**, so that the files land as:
   - `mods\BodyguardsPlus.asi`
   - (the addon writes its own data under `mods\Kerosene\addons\io.github.atatotata.bodyguardsplus\`)
3. Start the game. The addon's data folder (`settings.ini`, `state.ini`) is created on first run.

The zip has no data files to copy beyond the `.asi`; settings and saved guards are generated at runtime.

## Uninstall

Delete `mods\BodyguardsPlus.asi`. Optionally delete
`mods\Kerosene\addons\io.github.atatotata.bodyguardsplus\` to reset its settings and saved squad.

## Where the menu is

**Kerosene menu → Addons → Bodyguards+.** The root page puts the quick actions first (spawn, size, weapons, attack
aimed, follow, hold, bring, dismiss) and links to the detail pages after them.

## Features

- **Hire** - eight guard types (Private Security, Elite Coast Guard, Penthouse Security, Bouncers, Guardia, Hitman,
  Valentina's Bodyguard, Female Security), four gun loadouts plus Melee and Own Weapons, four toughness levels,
  squad size 1-7, spawn a squad, spawn one, or recruit the ped you are aiming at.
- **Orders** - attack the aimed ped, follow me, hold position, bring guards to me, dismiss all.
- **Behaviour** - defend you, back up your shots, ride with you (takes free seats, exits with you), keep up after
  teleports, and a formation spacing scale (Tight / Normal / Loose / Wide).
- **Targets & Pursuit** - automatic hostile classification, auto-attack of hostiles, pursuit of hostiles and of gang
  peds (by relation to you, or by Kerosene's gang label — see Limits), with an escalating per-episode cooldown (30 s / 90 s / 300 s, gang
  episodes capped at 90 s) and decay back to 30 s after a quiet minute. Point Guards caps simultaneous chasers;
  Pursuit Radius caps start/continue distance. Next-candidate selection skips cooling targets.
- **When You Go Inside (experimental)** - guards wait at the entrance or patrol a four-point loop while you are
  inside, with hysteresis on interior detection and a teleport guard. Default **off**.
- **Climb & Vault (experimental)** - a stuck guard probes one aligned chest-height line of sight (250 ms throttle)
  and either climbs/vaults or runs straight, with drop and water gates, a give-up timer, and a global off switch.
  Default **off**.
- **Weapons** - `armNow` with collection give, a per-ped `HAS_PED_GOT_WEAPON` verification pass, a melee close-range
  fix (combat ability 2, range 0), and a 5 s watchdog that only re-arms when the ped holds nothing, so it cannot
  thrash. On a Kerosene whose `ped_give_weapon` accepts this addon's spawned guards (the World-API fork), newly
  hired guards also get their melee items (the first equipped) and any gun-set items the collection left missing,
  given inside the spawn job through Kerosene; see Limits.
- **Down state** - a living guard observed down (health at or below a quarter of its configured maximum, never above
  100, or ragdolled with at most 100 health) is latched as standing down and gets no tasks, no `clearTasks`, no
  regroup, station, arm, health or strip work: the latch log is `wounded: <name> down (hp N), standing down until
  death`, once per latch. The latch clears on death (with the usual `Bodyguard down` notice), when the guard is
  back at its configured maximum health and not ragdolled, or when it is not ragdolled and its health has not
  dropped for about 4.5 s (`wounded: <name> not bleeding out (hp N stable), standing down cleared`) — a guard
  that is only hurt resumes follow/arm/harden on the next tick. Nothing heals a standing-down guard: later heals
  from the addon skip it, and reclaiming a down guard from `state.ini` adopts it without healing it. After a
  stability clear at hp H, low health alone latches again only if health drops below H (the cleared level resets
  once health is back above the down threshold), so a stable hurt guard does not latch again every tick; a guard
  that keeps losing health or stays ragdolled stays latched until it dies. 0.1.8 removed the two bleed-out status
  natives 0.1.6 used: they faulted in this game build.
- **Your Guards** - live health and distance for every slot.
- **Diagnostics** - state dump, arm, rearm (see the Melee limit below), native kill switch, and a native-fault reset.

## Differences from the built-in Kerosene Bodyguards

- **This is a separate squad manager, not the built-in feature.** An addon cannot reach into core Kerosene's
  Bodyguards page, so this addon hires and commands its own followers. Two squads with two sets of orders will fight
  over the same followers - **use one or the other, not both at once**.
- Core Kerosene's Ped ESP is a visuals feature; an addon cannot read it. This addon classifies hostiles itself with
  native relationship and combat checks (`IS_PED_IN_COMBAT` against you or a guard, relationship to your group,
  `IS_PED_SHOOTING`, damage attribution). Gang targets are peds whose relationship group has the `Hate` relationship
  toward you, or — with **Gang Targets: By gang label** — peds Kerosene's `ped_info` reports as
  `KEROSENE_CATEGORY_GANG`, whatever their relation to you (this is what lets your guards pursue a warring faction
  a mod like Ped War otherwise holds at RESPECT); without `ped_info` that option falls back to the Hate check and
  logs once. Expect slightly different target sets than core's ESP-based version.
- Core uses a build-specific combat data table for abilities/movement/ranges/combat flags. The addon cannot read it,
  so it **hardcodes the numeric ids for game build 1794606036** (Xbox Series 1.0.2.1) and degrades gracefully if the
  natives reject them.
- Core's model list and `state.ini` format are core-internal. The addon has its own `settings.ini` and `state.ini`
  in `mods\Kerosene\addons\io.github.atatotata.bodyguardsplus\`.
- No lab commands. They are core-only; the Diagnostics page replaces them with actions.
- Spawning uses Kerosene's `spawn_ped` (ABI 1.2) inside a Kerosene `post_job`; ViceHook's `spawnPed` is a
  defensive fallback for a table without `spawn_ped`. Armament is the weapon-collection give, plus (on a Kerosene
  whose `ped_give_weapon` accepts spawned guards) item gives inside the spawn job; see the Melee limit below.

## Coexistence with the built-in Bodyguards

Turn the built-in Kerosene **Bodyguards** feature off (or just do not use it) before using this addon. Both manage
the same followers; running both at once leads to two factions of orders and unpredictable guards. The addon does not
hook or modify core Kerosene, so disabling it leaves core untouched.

## Known limits

- **Melee** - on a Kerosene whose `ped_give_weapon` accepts this addon's `spawn_ped` guards (the World-API
  fork), the Melee setting works: inside the spawn job each hire has every firearm it carries removed (through
  `_REMOVE_PED_WEAPONS_OF_TYPE`, the same native Kerosene's own loadout apply clears guns with) and is then
  given the melee items (the first one equipped; the log says `armed (collection, N items via kerosene)`), and
  gun sets get the items a collection give left missing. The addon never calls the per-item async give directly
  — an incomplete item block built by this addon crashed the game in 0.1.1; it only ever goes through
  Kerosene's `ped_give_weapon`. Because the game's combat pick prefers the best weapon a ped carries, and the
  security models carry a firearm by default, the tick also handles a Melee guard holding something else: it
  re-equips the melee (at most once a second per guard, combat ability 2 / range 0 re-applied) and queues a
  worker job that takes the firearm off the body by its carry class — the remove skips weapons that have no
  object on the body yet, so a gun that survives the spawn-time strip is taken in play instead (the log says
  so, `melee strip: … removed … (class …)`); the re-equip stays as the fallback. The Melee setting never
  receives a weapon collection on any path. On stock
  Kerosene (no such acceptance, or no `ped_give_weapon` field at all) the gives are refused once
  (`KEROSENE_BAD_HANDLE`) and the addon falls back to the collection, exactly as in 0.1.2: a Melee guard then
  keeps only a melee weapon it already holds (for example a recruited ped) and otherwise fights with the melee
  combat style (close range, ability 2) and fists. A guard reclaimed from `state.ini` is never in Kerosene's
  spawned list, so it always gets the collection only. Verify with `HAS_PED_GOT_WEAPON`; the Diagnostics dump
  shows health but not the loadout.
- **Climb & Vault is experimental and default off.** The shape-test and climb natives are guarded and checked, but
  the exact task behaviour on ledges is unverified. Keep the kill switch within reach.
- **When You Go Inside (station) is experimental and default off.**
- **Pursuit** requires at least one weapon check to pass; guards without a usable weapon arm first and skip the chase
  for that tick.
- Twelve hostiles are added per scan at most, with a foe list cap of 24.
- Only one guard set at a time: the built-in Bodyguards or this addon.
- Hardcoded combat ids are only valid for game build 1794606036; other builds fall back to unarmed/simple behaviour
  for the affected settings.

## Troubleshooting

- Open **`mods\ViceHook.log`**. On load the addon logs `Bodyguards+ 0.1.8 ready (Kerosene <ver>, ABI 1.2, game
  <build>)`. If that line is missing, the addon did not load: check the ABI, that Kerosene is 0.13.1 or later,
  and that the `.asi` is directly in `mods\`.
- If the game crashes or a native faults, the addon's per-call SEH guard counts the fault and the Diagnostics
  **Status** row shows it. Use **Diagnostics → Native Kill Switch** to stop all native calls from this addon without
  unloading it; the log then shows `kill switch on: no more natives`. Turn it back off to resume.
- `Diagnostics → State dump` writes a guard/foe/state summary to the log for bug reports.

## Building from source

You need Visual Studio with the C++ desktop workload (x64 tools) and the Windows SDK.

- `build.bat` builds `build\BodyguardsPlus.asi` with `/W4 /O2 /MT` (static CRT).
- It uses the **vendored** addon header at `include\kerosene_addon.h` and the **vendored** ViceHook SDK at
  `third_party\vicehook\`, both copied from stock Kerosene 0.13.1. No external paths are needed.
- Override with environment variables if you keep your own copies: `KEROSENE_INCLUDE` (a folder containing
  `kerosene_addon.h`) and `VICEHOOK_SDK` (a folder containing `inc\natives.h` and `ViceHook.def` or `ViceHook.lib`).
- `package.ps1` runs `build.bat`, assembles `dist\kerosene-bodyguards-plus-v0.1.8.zip`, prints its SHA-256 and writes
  `dist\kerosene-bodyguards-plus-v0.1.8.zip.sha256`.

The build can run on a clean machine because the SDK headers are vendored. It still needs a real Visual Studio C++
toolchain; the GitHub-hosted `windows-latest` runner has one, but no CI workflow is shipped with this pre-release.

## Credits and licence

- **Bodyguards+** - MIT, Copyright (c) 2026 atatotata. See `LICENSE`.
- **Kerosene** - the addon is ported from Kerosene, MIT, Copyright (c) 2026 ACDevkit and the Kerosene contributors
  (https://github.com/ACDevkit/Kerosene, https://kerosene.gg). The addon header `include\kerosene_addon.h` is
  vendored from stock Kerosene 0.13.1.
- **ViceHook** - MIT (own code), Copyright (c) 2026 Ethan Aldrich
  (https://github.com/0x000NULL/vicehook); the generated `natives.h` and native database are under CC BY 4.0.
- **GTA VI NativeDB** - from ScriptHook VI (https://github.com/modpapi/scripthook-vi), CC BY 4.0.

Full third-party notices are in `THIRD-PARTY.md`. GTA VI is a trademark of Take-Two Interactive; this project is not
affiliated with Rockstar Games, Take-Two, ViceHook, ScriptHook VI, or the Kerosene authors.
