# Changelog

All notable changes to this project are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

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
