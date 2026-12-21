# Changelog

All notable changes to this project are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.1.8] - 2026-12-21

### Fixed

- Fixed: the guard down state no longer uses `IS_PED_IN_WRITHE` or `IS_PED_FATALLY_INJURED`
  (`0xD91829BF21492ADE` / `0xA912A57F27C6BAF8`). Those two bleed-out status natives, added in 0.1.6, faulted
  in the game on 12/21 (`native 0xD91829BF21492ADE: faulted (0xC0000005)`, then a 20 s stall and a crash) and
  are removed from the addon completely. The bleed-out behaviour stays, on safe signals only: a living guard
  is observed down at health ≤ a quarter of its configured maximum (never above 100), or ragdolled with
  health ≤ 100, and is latched as standing down once (`wounded: <name> down (hp N), standing down until
  death`). A standing-down guard gets no tasks, no `clearTasks`, no regroup, station, arm, health or strip
  work. The latch clears on death, when the guard is back at full health and not ragdolled, or when it is not
  ragdolled and its health has not dropped for 4.5 s (`wounded: <name> not bleeding out (hp N stable),
  standing down cleared`); the addon never heals a standing-down guard and a reclaim from `state.ini` adopts
  it without healing it. After a stability clear at hp H, low health alone latches again only if health drops
  below H (reset once health is back above the down threshold), so a stable hurt guard is not latched every
  tick. Latching also drops the guard's target, regroup/step-aside flags and station assignment.
  `isDown()` (targets and candidates) is back to health ≤ 20 or ragdoll with health ≤ 100.

## [0.1.7] - 2026-12-19

### Fixed

- Fixed: during a war between warring gang factions the guards barely pursued
  anyone - every pursuit ended within a few seconds (`(ended)`), new pursuits
  rarely started, and melee guards "stalled" 6-11 m from their target.
  `IS_PED_SHOOTING` was treated as hostility, so in a war every firing fighter
  was marked a direct foe, a pursued target preempted its own pursuit the
  moment it fired, and every stop (even "target down") put the target on a
  squad 30-90 s cooldown. A guard's own pursued target now never preempts,
  hostility is fighting the player or a guard, the defend scan no longer calls
  `GET_CURRENT_TARGET_FOR_PED`, cooldowns are only created for chase failures
  (stalled / timed out / out of range), pursuits can start while foes are
  present, melee guards engage inside the usual 20 m combat range, the
  candidate scan covers 64 nearby peds, and guards spread over distinct
  targets instead of mobbing the nearest one.

## [0.1.6] - 2026-12-19

### Fixed

- Fixed: mortally wounded guards spontaneously got back up and resumed fighting.
  The addon counted a guard down only at health ≤ 20 or ragdoll, so a ped in the
  state's bleed-out/writhe kept being re-tasked (fight/follow/climb/teleport)
  every tick, and every task cancelled the bleed-out animation. Guards are now
  detected down also when `IS_PED_FATALLY_INJURED` or `IS_PED_IN_WRITHE` holds,
  and a mortally wounded guard is told nothing until it dies: the tick, the
  regroup pass, the station enter/exit tasking, arming, health resets, the
  reclaim reset, and the melee strip all skip it, and `clearTasks` is never
  called on it. The wound is logged once per guard
  (`wounded: … mortally wounded (hp …), standing down until death`); the death
  path is unchanged.

## [0.1.5] - 2026-12-19

### Fixed

- Fixed: Melee guards still drew firearms in play (35 switch-backs in 2.5 minutes
  on the 0.1.4 build). The spawn-time strip only probed the weapon-set tables, so
  the default-inventory guns the security models carry
  (`F238661C` Moreland 850, `298D4E30` Duke 556, `7F0243FE` Pistol Story Version,
  plus `5875B5DC` Klose K17) were never seen by it, and a guard's default guns may
  have no object on the body yet at spawn, so the remove skipped them anyway
  (`kerosene-worldapi/src/weapons.cpp:241-245`). The spawn-time strip now probes
  the set tables **and** a known-gun table, and logs what went
  (`spawn i/n: firearms removed N (kept: … melee)`, or that some are still
  carried). When a Melee guard is holding something else in play, the tick now
  also queues a worker job that takes that gun off the body by its carry class,
  gives back any melee the remove also took, and re-equips the melee; the
  per-second melee-hold switch-back stays as the fallback.

## [0.1.4] - 2026-12-19

### Fixed

- Fixed: with the weapon setting on Melee, guards kept switching back to
  firearms in play. A guard's combat pick takes the best weapon it carries, and
  the security models carry a firearm in their default inventory, so a melee
  set at hire did not stick. A Melee hire now has every firearm removed in the
  spawn job (through Kerosene's own `_REMOVE_PED_WEAPONS_OF_TYPE`, the native
  its loadouts clear guns with) before the melee items are given, and the tick
  re-equips the melee (at most once per second per guard, logged once per held
  weapon) if the game still switches it out. The Melee setting never receives
  a weapon collection on any path. The Baseball Bat item now uses the
  catalogued hash `0x29E48687` (the old `0x185AE7B8` was refused with
  `KEROSENE_ERROR` on every hire).

## [0.1.2] - 2026-12-19

### Fixed

- Fixed: hiring guards could crash the game. The addon no longer calls the
  item-give native with an incomplete item block; the game processed that bogus
  block on its own thread and crashed (found by the 2026-12-19 diagnostic run,
  whose last log line was the give). A guard is armed with the weapon-collection
  give only, as core Kerosene's bodyguards are. Melee is now best-effort: a guard
  that already holds a melee weapon keeps it, otherwise it fights with the melee
  combat style and fists, since no safe per-item give is reachable from this
  addon (Kerosene's `ped_give_weapon` only accepts World-API-owned peds, which
  `spawn_ped` and reclaimed guards are not).

## [0.1.3] - 2026-12-19

### Added

- Melee and the missing extras of a gun set are now given through Kerosene's
  World-API `ped_give_weapon` when this Kerosene build exposes it and accepts
  this addon's `spawn_ped` guards (the World-API fork). Buying guards in a
  `post_job` (worker fiber) is the only place items are given; a Kerosene that
  refuses them (stock 0.13.1, or an older fork without the spawned-list rule)
  is logged once and the addon falls back to the weapon-collection give only.
  A guard reclaimed from `state.ini` is never in Kerosene's spawned list, so it
  gets `KEROSENE_BAD_HANDLE` and keeps the collection only. The raw item-give
  native is never called directly (it crashed the game in 0.1.1). The
  "Gang Targets" setting gains a third option, **By gang label**, which marks
  a ped a gang target when Kerosene's `ped_info` reports
  `category == KEROSENE_CATEGORY_GANG` regardless of its relation to the
  player — so a faction Ped War holds at RESPECT still gets pursued during a
  war. Without `ped_info` it falls back to the hate check and logs once.
- The addon header is now vendored from the Kerosene World-API fork
  (ABI 1.3); init requires only the stock 1.2 field prefix it calls
  unconditionally, so it still loads on stock Kerosene 0.13.1 (minor 2) and
  every World-API use is behind `KEROSENE_API_HAS`.

## [0.1.1] - 2026-12-18

### Fixed

- Fixed: guards are created through Kerosene's spawn path (ABI 1.2) instead of
  ViceHook's spawnPed, which crashed the game under load. Spawning is paced one
  guard per frame at most, with a per-guard log line so a crash log shows the
  last step reached. Dismiss and banish now delete a Kerosene-spawned guard
  through `delete_spawned` (falling back to the DELETE_PED native) so Kerosene's
  spawn bookkeeping stays consistent. Builds without `spawn_ped` keep the old
  ViceHook spawnPed path as a fallback.

## [Unreleased]

### Changed

- Rebased onto Kerosene v0.13.1-alpha: re-vendored `include/kerosene_addon.h`
  (addon ABI 1.2) and the ViceHook SDK (`inc/main.h`, `inc/types.h`,
  `ViceHook.def`, `LICENSE`, `NOTICE.md`; `inc/natives.h` and
  `inc/nativecaller.h` unchanged). Requires Kerosene 0.12.1-alpha or newer.
  No source behaviour change; upstream `src/builds` still targets game build
  1794606036 and upstream `src/bodyguards.cpp` changes since 0.12.0 are
  menu-text only.

## [0.1.0] - 2026-12-12

### Added

- First public pre-release of Bodyguards+, a standalone bodyguard squad addon
  for stock Kerosene 0.11.0-alpha (addon ABI 1.1).
- Hire eight guard types with four gun loadouts plus Melee and Own Weapons,
  four toughness levels, squad size 1-7; spawn a squad, spawn one, or recruit
  the aimed ped.
- Orders: attack aimed ped, follow, hold position, bring guards, dismiss.
- Behaviour: defend you, back up your shots, ride with you, keep up after
  teleports, formation spacing scale.
- Hostile classification, auto-attack, and pursuit with an escalating
  per-episode cooldown, plus gang-target pursuit.
- Experimental, default-off "When You Go Inside" (station) and "Climb & Vault".
- Weapons arming with a per-ped verification pass and a non-thrashing watchdog.
- Live guard health/distance and a Diagnostics page (state dump, arm, rearm,
  native kill switch, fault reset).

### Notes

- Untested pre-release: not yet verified in game.
- Separate squad manager from Kerosene's built-in Bodyguards; use one at a time.
- Combat data ids are hardcoded for game build 1794606036 (Xbox Series 1.0.2.1).
