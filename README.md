# Age of Agents RTS v2

**AI-First open-source deterministic RTS** — built with a cross-platform C++17 fixed-point simulation core, Godot 4 3D client, and non-cheating neural-network AI running via ONNX Runtime.

> **Project Status:** **M0 — C API v1.0 FROZEN**. See [`docs/ARCHITECTURE_V2.md`](docs/ARCHITECTURE_V2.md) for the locked architecture, [`docs/CAPI_V1_SPEC.md`](docs/CAPI_V1_SPEC.md) for the frozen field-by-field specification, [`core/capi/aoa_capi_v1.h`](core/capi/aoa_capi_v1.h) for the C99 ABI header, and [`docs/ASSET_CONTRACT.md`](docs/ASSET_CONTRACT.md) for the `glTF 2.0` hot-swap asset pack contract.

## Core Pillars

- **Deterministic Fixed-Point Core (`core/`)**: Pure C++17 (`Q16.16` `Fixed32` with `int64_t` intermediates, deterministic PRNG, `XXH64` state checksums) supporting bit-exact cross-OS determinism (Windows x64 / macOS ARM64 / Linux x64) and KB-scale `.aoarep` replays. *(Multiplayer Lockstep networking is deferred post-v1.0; the core stays 100% network-ready with zero rewrite needed.)*
- **Full AoE4-Scale Day-1 Protocol**: Official 5-tier square map sizes (`104×104` Micro to `256×256` Gigantic), 200-pop economy & combat, land/water/wall-top 3-layer `16×16` chunked flow-fields, Stealth Forests, Cavalry Charge & Spearman Bracing, 4 Formations, Siege Pack/Unpack & Field Construction, Torch & Fire Armor, Monk Relic AoE Conversion (Wololo) & Healing, Boiling Oil, Market Exchange, Pro Scouts, 3 Victory Conditions (Landmarks / Sacred Sites / Wonder), Season 3 naval counter-triangle, and Influence hooks for v1.1 asymmetric civilizations (original historical naming & balance).
- **Non-Cheating End-to-End Neural AI (`20M–25M` Actor + `~10M–15M` Privileged Critic)**: Fog-of-war-compliant `48×64×64` spatial grid + unified static `448×44` entity slots + `12×6×6` local fine-tile patch + bilinear candidate catalog heads + `24`-verb 3-stage conditional masks computed inside `core/`. Scale-agnostic C ABI allows distilling into `50M–60M+` models later.
- **Zero-Loop Static ONNX Runtime (`ai_runtime/`)**: DirectML / CoreML / CPU auto-fallback targeting mainstream GPUs / Apple Silicon, with deterministic staggered scheduling (`tick % 8 == player_slot`) and fixed `T + 4` tick command latency.
- **Godot 4 3D Client & Hot-Swappable Assets (`client_godot/`)**: Standard Godot 4 3D whitebox/rigged `glTF 2.0` packs & standard LOD in M2 (custom GPU VAT skeletal baking deferred to post-v1.0 optimization).

## Training Hardware Strategy

- **Primary Local Training**: i9-14900HX + 16GB RAM + **RTX 4060 Laptop (8GB, BF16 Tensor Cores)** — `32×128` buffer (`~1.30 GiB`) + `microbatch=16`
- **Burst Sprint Training**: **Colab NVIDIA L4 (24GB, Google One Pro quota)** — `64×128` buffer (`~2.60 GiB`)
- **Dev / Godot / Replay Gen**: Mac mini M4 (24GB) — daily engineering, 5-min smoke tests, CPU Bot `.aoarep` batch generation
- **24h CI & AI Ladder**: Oracle ARM64 VPS (4c / 24GB, headless)

## Roadmap

- **M0** — Repo skeleton, cross-OS CMake & `XXH64` CI, `Fixed32`, frozen `aoa_capi_v1.h`, `glTF 2.0` contract
- **M1** — Headless C++17 full-mechanics simulation kernel (`>= 2,000 ticks/s` single-core @ 400-unit skirmish)
- **M2** — Godot 4 3D whitebox client (mainstream GPUs/M4, standard rigs/LOD), GDExtension, fog of war, `.aoarep` replay
- **M3** — Phase A: 6 land teaching Bots + concurrent `.aoarep` streaming BC + `20M–25M` static ONNX export
- **M4** — First playable Windows/macOS build & Open AI Arena SDK slots
- **M5** — PFSP training (Phase A land → Phase B naval/wall/full-mechanics unlock, `kl_bc_coef → 0`) + Oracle VPS 24h ladder
- **M6+** — Detailed medieval art pack swap (optional GPU VAT), Lockstep networking layer, v1.1 asymmetric civilizations & optional `50M–60M+` distillation

## Licensing

- **Code & AI Weights**: [Apache-2.0](LICENSE)
- **Art Assets & Game Data**: CC-BY-4.0 / CC0 (per pack manifest)

*Original v1 prototype history and benchmarks are archived in `loriginaa/dgsd`.*
