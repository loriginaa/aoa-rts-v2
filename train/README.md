# `train/` — PyTorch Training Pipeline (BC + PFSP)

> **M0 Status:** Skeleton placeholder. Populated in **M3** (Behavior Cloning & ONNX Export) and **M5** (PFSP Self-Play).

Contains the Python/PyTorch neural AI training stack consuming `core/` exclusively via the frozen C ABI (`core/capi/aoa_capi_v1.h`):

- **Model Architecture (`~20M–25M` Actor + `~10M–15M` Privileged Critic)**:
  - U-Net spatial pyramid over `48×64×64` Actor spatial grid + `12×6×6` fine patch head.
  - 4-layer Pre-LN Entity Transformer (`d_model=256`) over static `448×44` `fp16` entity slots.
  - `768`-dim LayerNorm-GRU temporal backbone + 3-stage conditional action heads + Option B bilinear catalog heads.
  - Training-only unmasked `24×64×64` + `8×32` Privileged Critic (`aoa_get_privileged_obs`) stripped before ONNX export.
- **Concurrent `.aoarep` Streaming BC (M3)**: 64–128 parallel replay playback workers filling a shuffled `T=128` chunk pool (`bf16` on RTX 4060 Laptop / Colab L4).
- **PFSP League & Exploiter Loop (M5)**: Phase A (land) → Phase B (naval/wall/full mechanics) with `kl_bc_coef → ~0`, asynchronous end-of-episode value backfill, and static ONNX `fp16` export.

See [`docs/ARCHITECTURE_V2.md`](../docs/ARCHITECTURE_V2.md) and [`docs/CAPI_V1_SPEC.md`](../docs/CAPI_V1_SPEC.md).
