# `client_godot/` — Godot 4 3D Client & GDExtension

> **M0 Status:** Skeleton placeholder. Populated in **M2** (Playable Whitebox & Replay) and **M4** (Playable Release + AI Integration).

Contains the Godot 4 3D frontend and C++17 GDExtension bridge connecting directly to `core/` via `aoa_capi_v1.h`:

- **GDExtension Bridge**: Zero-copy bridge driving `AoaWorld` ticks, rendering unit/building interpolation, submitting unified `AoaHumanCommand` inputs, and streaming `.aoarep` replays.
- **M2 Mainstream GPU & Apple Silicon M4 Rendering**: Standard Godot 4 3D rigged/whitebox `glTF 2.0` loading from [`assets_pack/`](../assets_pack/README.md), standard instancing/batching, and `LOD0..LOD2` switching per [`docs/ASSET_CONTRACT.md`](../docs/ASSET_CONTRACT.md) (GPU VAT baking deferred to M6+).
- **RTS Gameplay UX**: Fog-of-war & Stealth Forest visualization, box/type selection, control groups, 4 formations, wall/gate placement preview, minimap, and replay spectator HUD. *(Multiplayer Lockstep networking layer deferred to M6+.)*

See [`docs/ARCHITECTURE_V2.md`](../docs/ARCHITECTURE_V2.md) and [`docs/ASSET_CONTRACT.md`](../docs/ASSET_CONTRACT.md).
