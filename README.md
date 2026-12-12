# Bodyguards+

A standalone bodyguard squad addon for **stock Kerosene v0.11.0-alpha**. It is a Kerosene addon (ABI 1.1, no
World API) and it does not patch or hook core Kerosene, so it keeps working across new alphas as long as the addon
API does.

`BodyguardsPlus.asi` is a **self-contained squad manager**: it hires, tasks and persists its own guards. An addon
cannot reach into core Kerosene's Bodyguards feature, so **use either this addon or the core Bodyguards page, not
both at once**. Two squads with two sets of orders will fight over the same followers.

## Features

- **Hire** - eight guard types (Private Security, Elite Coast Guard, Penthouse Security, Bouncers, Guardia, Hitman,
  Valentina's Bodyguard, Female Security), four gun loadouts plus Melee and Own Weapons, four toughness levels,
  squad size 1-7, spawn a squad, spawn one, or recruit the ped you are aiming at.
- **Orders** - attack the aimed ped, follow me, hold position, bring guards to me, dismiss all.
- **Behaviour** - defend you, back up your shots, ride with you (takes free seats, exits with you), keep up after
  teleports, and a formation spacing scale (Tight / Normal / Loose / Wide).
- **Targets & Pursuit** - automatic hostile classification, auto-attack of hostiles, pursuit of hostiles and of
  gang peds whose relationship group hates you, with an escalating per-episode cooldown (30 s / 90 s / 300 s, gang
  episodes capped at 90 s) and decay back to 30 s after a quiet minute. Point Guards caps simultaneous chasers;
  Pursuit Radius caps start/continue distance. Next-candidate selection skips cooling targets.
- **When You Go Inside (experimental)** - guards wait at the entrance or patrol a four-point loop while you are
  inside, with hysteresis on interior detection and a teleport guard.
- **Climb & Vault (experimental)** - a stuck guard probes one aligned chest-height line of sight (250 ms throttle)
  and either climbs/vaults or runs straight, with drop and water gates, a give-up timer, and a global off switch.
- **Weapons** - `armNow` with collection give, a per-ped `HAS_PED_GOT_WEAPON` verification pass, a melee close-range
  fix (combat ability 2, range 0), and a 5 s watchdog that only re-arms when the ped holds nothing, so it cannot
  thrash.
- **Your Guards** - live health and distance for every slot.
- **Diagnostics** - state dump, arm, rearm (allows item gives), native kill switch, and a native-fault reset.

Root page puts the quick actions first (spawn, size, weapons, attack aimed, follow, hold, bring, dismiss) and links
to the detail pages after them, matching the current in-core menu layout.

## Differences from core Bodyguards

- Core Kerosene's Ped ESP is a visuals feature; an addon cannot read it. This addon classifies hostiles itself with
  native relationship and combat checks (`IS_PED_IN_COMBAT` against you or a guard, relationship to your group,
  `IS_PED_SHOOTING`, damage attribution). Gang targets are peds whose relationship group has the `Hate` relationship
  toward you. Expect slightly different target sets than core's ESP-based version.
- Core uses a build-specific combat data table for abilities/movement/ranges/combat flags. The addon cannot read it,
  so it hardcodes the numeric ids for game build **1794606036** (Xbox Series 1.0.2.1) and degrades gracefully if the
  natives reject them.
- Core's model list and `state.ini` format are core-internal. The addon has its own `settings.ini` and `state.ini`
  in `mods\Kerosene\addons\io.github.otattemita.bodyguardsplus\`.
- No lab commands. They are core-only; the Diagnostics page replaces them with actions.
- Spawning uses ViceHook's `spawnPed` inside a Kerosene `post_job`, not core's `vspawn`. Core's item give is
  likewise unavailable; melee items are a best-effort item give, see Limits.

## Limits

- **Melee** - there is no simple give-weapon native in this SDK. The addon attempts the async item give (the same
  one core uses) and then sets the current weapon. If the item give is refused by the game, the guard still gets the
  melee combat style (close range, ability 2) and fights with fists. Verify with `HAS_PED_GOT_WEAPON`; the
  Diagnostics dump shows health but not the loadout.
- **Climb & Vault is experimental and default off.** The shape-test and climb natives are guarded and checked, but
  the exact task behaviour on ledges is unverified. Keep the kill switch within reach.
- **When You Go Inside is experimental and default off.**
- **Pursuit** requires at least one weapon check to pass; guards without a usable weapon arm first and skip the
  chase for that tick.
- Twelve hostiles are added per scan at most, with a foe list cap of 24.
- Only one guard set at a time: core Bodyguards or this addon.

## Files

```
build.bat                   build script (MapContrib pattern)
src/bodyguardsplus.cpp      the addon
```

Build with `build.bat`. It defaults to `KEROSENE_INCLUDE=C:\TMP\opencode\kerosene-pr-mapesp\include` (ABI 1.1) and
`VICEHOOK_SDK=C:\TMP\opencode\kerosene-0110\sdk\vicehook`; override both with environment variables. The output is
`build\BodyguardsPlus.asi` (`/W4`, `/O2`, static CRT).

## Settings

`settings.ini` (addon data dir) stores hire defaults and every toggle. `state.ini` stores the guard handles
(`ahex:bhex` list) plus the owning process id, so a plugin reload reclaims the existing squad and a new game run
ignores stale handles. New options (ESP assault, pursuits, station, climb) default off.

## Known runtime assumptions (untested)

- ViceHook `spawnPed` is callable from a Kerosene `post_job` worker and returns a valid ped; the addon re-shows it
  because async game creation can leave it invisible.
- The combat native ids for build 1794606036 are accepted by the ped combat natives.
- `GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD` returns a usable ground height for interior/roof rejection.
- Relationship value `5` means `Hate` for the gang classification.
- The shape test returns status 2 with a valid hit flag on this build.
