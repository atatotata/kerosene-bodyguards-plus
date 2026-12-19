# Vendored header

`kerosene_addon.h` is copied unchanged from the Kerosene **fork** at
atatotata/Kerosene, branch `feature/world-api-0.13.1`:

- Source: `G:\Downloads\Game Mods & Tools\Kerosene\kerosene-worldapi\include\kerosene_addon.h`
- Commit: `dfff4732d8dbb35818cff3942efd3b69370e6c34`
  ("Fixes: restore minor gate, guarded side/home reads, ABI 1.3 comments")
- Layout: a **superset** of stock Kerosene 0.13.1's `KeroseneApiV1`. The stock
  ABI 1.2 field prefix is byte-identical (all of upstream's fields, in the same
  order, ending at `get_player_position`); the fork then appends its World API
  (`player_pos` onward) and adds no fields in between. ABI major stays 1, minor
  becomes 3.

Bodyguards+ therefore gates on the **stock prefix** only (see
`kerosene_addon_init` in `../src/bodyguardsplus.cpp`): the full-size-table size
check of 0.1.2 would refuse stock Kerosene 0.13.1 (minor 2, shorter table), so
init requires only the ABI-1.2 fields this addon calls unconditionally, and
every World-API use (`ped_give_weapon`, `ped_info`) is behind
`KEROSENE_API_HAS`. Stock builds load fine and fall back to collection-only
arming and the hate check for gang targets.
