# Vendored header

`kerosene_addon.h` is copied unchanged from the Kerosene **fork** at
atatotata/Kerosene, branch `feature/world-api-0.14.2`:

- Source: `G:\Downloads\Game Mods & Tools\Kerosene\kerosene-worldapi\include\kerosene_addon.h`
- Commit: `212cf011b6fb3f4ece6897baf0f57a0c166067e0`
  ("Rebase fix: fork ABI 1.6 (minor 6) on upstream 0.14.2, restore World API helpers")
- SHA-256: `C46C112F2D8C751F71A1B07E814297EBDFD2EA71685557763B69374F3975122E`
- Layout: a **superset** of stock Kerosene 0.14.2-alpha's `KeroseneApiV1`. The
  stock ABI 1.3 field prefix comes first and is byte-identical (all 98 of
  upstream's call fields, in the same order, ending at the stock 1.3 tail); the
  fork then appends its World API tail (`player_pos` onward) after it and adds
  no fields in between. ABI major stays 1; the header's own minor is the fork's
  6.

Bodyguards+ does not report the header's minor and does not size-check the full
fork table (see `kerosene_addon_info` / `kerosene_addon_init` in
`../src/bodyguardsplus.cpp`):

- It reports `abi_minor = 2`, the lowest explicit ABI minor it actually needs
  (stock ABI 1.2: `spawn_ped` / `delete_spawned` are its newest stock calls).
  Stock hosts of 0.12.1+ and fork hosts all accept that.
- Init requires only the stock ABI 1.2 fields it calls unconditionally
  (`register_tick`, `post_job`, the menu builders, `notify`, `log`,
  `get_data_dir`), via `KEROSENE_API_HAS`. It never compares `api->size` with
  `sizeof(KeroseneApiV1)`, so a stock 0.14.2-alpha host (table ends at stock
  ABI 1.3) or a stock 0.13.1 host (minor 2) loads fine; the offsets are the same
  because the stock prefix is byte-identical.
- Every fork-only World-API use (`ped_give_weapon`, `ped_info`) sits at a field
  offset past the stock 1.3 table and is behind `KEROSENE_API_HAS`
  (`api->size >= offsetof(...) + sizeof(field)`). On stock hosts those checks
  are false, so the addon falls back to collection-only arming and the hate
  check for gang targets.
