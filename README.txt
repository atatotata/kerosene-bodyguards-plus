// Short install notes shipped inside the release zip.
Bodyguards+ v0.1.8 - UNTESTED PRE-RELEASE
===========================================

A standalone bodyguard squad addon for stock Kerosene 0.13.1-alpha (addon ABI 1.2).

WARNING: This pre-release has not been tested in game. Back up your setup,
keep mods\ViceHook.log open, and expect to use the Diagnostics kill switch.

Requirements
------------
- Kerosene 0.13.1 or later recommended. Init requires the full-size API table,
  so ViceHook spawnPed is only a defensive fallback for a table without spawn_ped.
- ViceHook (ships with Kerosene).
- GTA VI Xbox Series build 1.0.2.1 (PE timestamp 1794606036) under VIctory, offline.

Install
-------
1. Make sure Kerosene 0.13.1 or later is installed and working.
2. Unzip this archive into the game folder so that the file lands as:
       mods\BodyguardsPlus.asi
3. Start the game. The addon creates its data folder on first run:
       mods\Kerosene\addons\io.github.atatotata.bodyguardsplus\
4. Open the menu at:  Kerosene menu -> Addons -> Bodyguards+

Coexistence
-----------
Bodyguards+ is a separate squad manager from Kerosene's built-in Bodyguards.
Use one at a time; running both will fight over the same followers.

Uninstall
---------
Delete mods\BodyguardsPlus.asi. Optionally delete the addon data folder to
reset settings and the saved squad.

Notes
-----
- "When You Go Inside" (station) and "Climb & Vault" are experimental and
  default OFF.
- Combat data ids are hardcoded for game build 1794606036.
- A downed (bleeding-out) guard is left alone (no tasks, no clearTasks) until it dies, its health is back at
  full and it is not ragdolled, or its health holds steady (not ragdolled) for about 4.5 s - then the addon
  resumes follow/arm/harden. The addon does not heal it, and a reclaim from state.ini adopts a down guard
  without healing it. 0.1.8 removed the two bleed-out status natives 0.1.6 used: they faulted.
- Troubleshooting: see mods\ViceHook.log for the line
  "Bodyguards+ 0.1.8 ready (...)".

Licence: MIT (see LICENSE). Third-party notices: see THIRD-PARTY.md.
