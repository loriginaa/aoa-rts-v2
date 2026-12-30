# `tools/` — Asset Validation, Packaging & Developer Utilities

> **M0 Status:** Skeleton placeholder. Populated in **M2+** alongside `client_godot/` and `assets_pack/`.

Houses offline validation, conversion, and developer tooling:

- **Asset Pack Validator (M2)**: Validates `pack_manifest.json` schema, `glTF 2.0` coordinate conventions (`+Y` up, `+Z` forward, `1m = 1 fine tile`), AoE4 footprint bounds, required skeleton bone names, `socket_*` transforms, animation clip/event markers, LOD budgets, ORM/team-color masks, and `CC-BY-4.0`/`CC0` license metadata per [`docs/ASSET_CONTRACT.md`](../docs/ASSET_CONTRACT.md).
- **Packaging & Inspection Helpers**: Replay/benchmark inspection scripts and release packaging helpers.
- **Post-v1.0 Optimization Scripts (M6+)**: Optional GPU VAT skeletal baking pipeline scripts (explicitly deferred past M2).
