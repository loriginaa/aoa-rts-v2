# `data/` — Data-Driven Game Rules & Map Templates

> **M0 Status:** Skeleton placeholder. Populated in **M1**.

Contains deterministic data-driven game balance and layout tables (TOML/JSON) loaded by `core/` at world initialization (`aoa_create()`):

- **Civilization & Catalog Definitions**: Standard universal v1.0 civilization tech tree and v1.1 asymmetric civilization extensions mapped to `AoaCivCatalog` (`BUILD[32]` / `TRAIN[32]` / `TECH[64]`, `32`-float semantic attribute vectors, and `civ_trait_vector[16]`).
- **Units, Buildings, Naval & Technologies**: Costs, train/research times, `Fixed32` speeds/ranges, melee/ranged/fire armor, counter multipliers, charge/bracing, siege pack/unpack, and influence aura parameters.
- **5-Tier AoE4 Map Templates**: Square map generation presets aligned 1:1 with `docs/CAPI_V1_SPEC.md` (`104×104` Micro, `128×128` Small, `160×160` Medium, `192×192` Large, `256×256` Gigantic), resource clusters, Stealth Forests, Sacred Sites, Neutral Trade Posts, and shore/deep-water geometry.

**Licensing:** Game data files are licensed under CC-BY-4.0 / CC0 (original historical naming & balance). See [`docs/ARCHITECTURE_V2.md`](../docs/ARCHITECTURE_V2.md).
