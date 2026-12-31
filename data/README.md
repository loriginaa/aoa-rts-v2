# `data/` — Data-Driven Game Rules & Map Templates

> **M1a Status:** Populated with deterministic JSON data tables for the `standard_universal_v1` ruleset and 5-tier AoE4 square maps, parsed without floating-point arithmetic by `aoa::sim::json` (`core/sim/json_lite.*`) and `aoa::sim::Ruleset` (`core/sim/ruleset.*`).

## Files

- **`data/ruleset_v1.json`**: Defines the v1.0 standard universal civilization (`standard_universal_v1`):
  - Starting resources (`200` Food, `150` Wood, `100` Gold, `0` Stone), `pop_hard_cap = 200`, `sacred_victory_ticks = 9600` (10m @ 16 Hz), `wonder_victory_ticks = 14400` (15m @ 16 Hz), and `civ_trait_fx[16]`.
  - **23 Units (`slot 0..22`)**: Villager, Scout, infantry, archers/gunpowder, cavalry, Monk, siege, traders, and Season 3 naval vessels with `Fixed32` speeds/ranges/radii, armor, counter masks, and semantic `ATTR_*` flags.
  - **32 Buildings (`slot 0..31`)**: Town Center, economy/drop-off, military production, Blacksmith/Keep `influence_aura` hooks, Landmarks, Wonder, Palisade/Stone walls/gates/towers/ramps, and infantry field siege (`field_battering_ram`, `field_siege_tower`).
  - **44 Technologies (`slot 0..43`)**: Blacksmith, economy, Monastery, University, Dock, and dual-landmark Age-Up technologies (`AgeUpLandmark`).
  - Parity verified via `Ruleset::xxh64() == Ruleset::make_default().xxh64()`.
- **`data/maps_v1.json`**: Defines map tiers and procedural map generator presets (`core/sim/map_gen.*`):
  - **`map_tiers`**: The 5 canonical AoE4 square map sizes aligned 1:1 with `docs/CAPI_V1_SPEC.md` (`micro` `104×104` [`1v1_default: true`], `small` `128×128` [`1v1_default: true`], `medium` `160×160`, `large` `192×192`, `gigantic` `256×256`).
  - **`map_presets`**: `dry_arabia`, `archipelago`, `hill_and_dale`, and `king_of_the_hill` (water ratios, Stealth Forests, Sacred Sites, Neutral Trade Posts, Relics, cliffs/elevation, resource clusters, Deer, Boars, Sheep, and Berries).

**Licensing:** Game data files are licensed under CC-BY-4.0 / CC0 (original historical naming & balance). See [`docs/ARCHITECTURE_V2.md`](../docs/ARCHITECTURE_V2.md).
