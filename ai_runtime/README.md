# `ai_runtime/` — ONNX Runtime C++ Inference & Open AI Arena

> **M0 Status:** Skeleton placeholder. Populated in **M4** (consuming frozen [`core/capi/aoa_capi_v1.h`](../core/capi/aoa_capi_v1.h)).

Houses the zero-loop static ONNX Runtime inference engine and open AI plugin slot host:

- **Execution Providers**: Cross-platform GPU/NPU acceleration with automatic fallback (`DirectML` on Windows, `CoreML` on macOS Apple Silicon, `CPU` fallback).
- **Static Multi-Subgraph Execution**:
  1. `catalog_encoder.onnx` (run once per match to cache `K_build`, `K_train`, `K_tech`).
  2. `encoder_and_stage1.onnx` → `stage2_source_or_coarse.onnx` → `stage3_target_or_fine.onnx` (per decision tick).
- **Deterministic Scheduling**: Strictly adheres to staggered `tick % 8 == player_slot` observation/inference and `exec_tick = tick + 4` (`AOA_AI_CMD_DELAY_TICKS`) command submission, including replay-takeover GRU warmup.
- **Open AI Arena SDK**: Standardized C ABI slot interface allowing third-party bots and neural agents to compete fairly without fog-of-war access (`AOA_NO_PRIVILEGED`).

See [`docs/ARCHITECTURE_V2.md`](../docs/ARCHITECTURE_V2.md) and [`docs/CAPI_V1_SPEC.md`](../docs/CAPI_V1_SPEC.md).
