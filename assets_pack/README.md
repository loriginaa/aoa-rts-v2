# `assets_pack/` — Default Whitebox / Low-Poly `glTF 2.0` Asset Pack

> **M0 Status:** Skeleton placeholder. Populated in **M2** per [`docs/ASSET_CONTRACT.md`](../docs/ASSET_CONTRACT.md).

Holds the default reference `glTF 2.0` (`.glb`) hot-swappable asset pack used by `client_godot/`:

- **M2 Target**: High-readability whitebox / low-poly rigged 3D models matching exact AoE4 tile footprints (`4×4` TC, `2×2` House/Farm, `1×1` Wall, `4×1` Gate, etc.), standard humanoid/cavalry/siege/naval bone hierarchies, `socket_*` hardpoints, canonical animation clips, and team-color masking.
- **Hot-Swap Contract**: Compliant with `contract_version: "1.0"` in [`docs/ASSET_CONTRACT.md`](../docs/ASSET_CONTRACT.md) so detailed M6+ medieval art packs or community packs can replace this directory with zero code changes.

**Licensing:** Art assets and pack manifests are licensed under `CC-BY-4.0` or `CC0-1.0` (per `pack_manifest.json`).
