# Age of Agents RTS v2

**AI-First open-source deterministic RTS** — built with a cross-platform C++17 fixed-point simulation core, Godot 4 3D client, and non-cheating neural-network AI running via ONNX Runtime.

> **Project Status:** Pre-M0 Contract Freeze Review. See [`docs/ARCHITECTURE_V2.md`](docs/ARCHITECTURE_V2.md) for the locked architecture and [`docs/CAPI_V1_SPEC.md`](docs/CAPI_V1_SPEC.md) for the draft `core/capi/aoa_capi_v1.h` specification awaiting freeze sign-off.

## Core Pillars

- **Deterministic Fixed-Point Core (`core/`)**: Pure C++17 (`Q16.16` `Fixed32` with `int64_t` intermediates, deterministic PRNG, `XXH64` state checksums) supporting bit-exact cross-OS Lockstep multiplayer (Windows x64 / macOS ARM64 / Linux x64) and KB-scale `.aoarep` replays.
- **Full Day-1 Protocol**: 200-pop economy & combat, land/water/wall-top 3-layer `16×16` chunked flow-fields, siege-tower wall boarding, full tech tree, dynamic wildlife/relics/trade, and data-driven multi-civilization rulesets (original historical naming & balance).
- **Non-Cheating End-to-End Neural AI (`12M–15M`)**: Fog-of-war-compliant `44×64×64` spatial grid + unified static `448` entity slots + `6×6×12` local fine-tile patch + bilinear candidate catalog heads + 3-stage conditional masks computed inside `core/`. Trained with privileged critic (full-episode terminal return backfill), auxiliary heads, streaming `.aoarep` multi-worker BC, and PFSP league self-play.
- **Zero-Loop Static ONNX Runtime (`ai_runtime/`)**: DirectML / CoreML / CPU auto-fallback with deterministic staggered scheduling (`tick % 8 == player_slot`) and fixed `T + 4` tick command latency.
- **Godot 4 3D Client & Hot-Swappable Assets (`client_godot/`)**: Hybrid LOD (`Skeleton3D` near-field + `MultiMeshInstance3D` GPU skinning/VAT far-field) fed by standard `glTF 2.0` packs via `tools/bake_asset_pack.gd`.

## Roadmap

- **M0** — Repo skeleton, cross-OS CMake & `XXH64` CI, `Fixed32`, frozen `aoa_capi_v1.h`, `glTF 2.0` contract
- **M1** — Headless C++17 land/naval/wall simulation kernel (`>= 2,000 ticks/s` single-core @ 400-unit skirmish)
- **M2** — Godot 4 3D whitebox client, GDExtension, fog of war, LOD/VAT pipeline, `.aoarep`, 2P LAN Lockstep
- **M3** — Phase A: 6 land teaching Bots + concurrent `.aoarep` streaming BC + static ONNX export
- **M4** — First playable Windows/macOS build & Open AI Arena SDK slots
- **M5** — PFSP training (Phase A land → Phase B naval & wall-boarding unlock) + Oracle VPS 24h ladder
- **M6** — Detailed medieval art pack swap & v1.1 asymmetric civilizations (warm-start fine-tuning, zero ONNX contract breaks)

## Licensing

- **Code & AI Weights**: [Apache-2.0](LICENSE)
- **Art Assets & Game Data**: CC-BY-4.0 / CC0 (per pack manifest)

*Original v1 prototype history and benchmarks are archived in `loriginaa/dgsd`.*
