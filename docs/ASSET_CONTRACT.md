# `aoa-rts-v2` Asset Pack Contract (`glTF 2.0` Hot-Swap Specification v1.0)

> **Contract Version:** `1.0` (M0 Locked Baseline)  
> **Aligned Architecture:** [`docs/ARCHITECTURE_V2.md`](ARCHITECTURE_V2.md) | [`docs/CAPI_V1_SPEC.md`](CAPI_V1_SPEC.md)  
> **Default Reference Pack:** [`assets_pack/`](../assets_pack/README.md)  
> **Target Engine:** Godot 4.x (`glTF 2.0` `.glb` / `.gltf`+`.bin`)

This document defines the canonical `glTF 2.0` hot-swap asset pack contract for `aoa-rts-v2`. Any compliant asset pack—from the M2 whitebox/low-poly reference pack to detailed M6+ realistic medieval packs or community mods—can replace another **without modifying C++ simulation code, C ABI structs, or Godot client logic**.

---

## 1. Contract Goals & M2 Strategy

1. **Zero-Code-Change Hot-Swapping**: The C++17 simulation kernel (`core/`) and Godot 4 client (`client_godot/`) reference entities strictly by canonical `asset_id` strings mapped via `pack_manifest.json`. Replacing `assets_pack/` with an external pack directory swaps meshes, rigs, animations, materials, and props transparently at load time.
2. **M2 Mainstream GPU & Apple Silicon M4 Strategy**:
   - Standard Godot 4 3D rigged/whitebox `glTF 2.0` (`.glb` binary preferred; `.gltf` + `.bin` + textures permitted).
   - Standard Godot 4 `Skeleton3D` / `AnimationPlayer`, `MultiMeshInstance3D` instancing/batching for static props and non-rigged geometry, and discrete `LOD0..LOD2` visibility switching.
   - Custom GPU Vertex Animation Texture (VAT) skeletal baking is **explicitly deferred to M6+ optimization** so M2 delivers rapidly and runs cleanly on mainstream discrete GPUs and Apple Silicon M4 without custom shader-baking bottlenecks.
3. **Gameplay Readability & Determinism Separation**:
   - Visual assets **never** feed back into deterministic simulation logic (`core/sim/` uses `data/` footprints, collision radii, and `Fixed32` coordinates).
   - Asset footprints and origin planes must match the simulation's logical tile dimensions so selection rings, wall snapping, gate alignment, and projectile impact sockets align visually.

---

## 2. Pack Directory Layout & `pack_manifest.json` Schema

### 2.1 Pack Directory Structure

```text
<pack_root>/
├── pack_manifest.json       # Required root manifest (contract_version "1.0")
├── LICENSE.txt              # Full CC-BY-4.0 or CC0-1.0 license text
├── ATTRIBUTION.md           # Author credits & derivative notices (required for CC-BY-4.0)
├── models/
│   ├── units/               # Infantry, ranged, cavalry, siege, monks, villagers
│   ├── naval/               # Fishing, trade, arrow, demo, springald/ballista, transport ships
│   ├── buildings/           # TC, houses, farms, military, landmarks, wonders, docks
│   ├── walls/               # Wood/stone wall segments, gates, wall towers, wall ramps
│   └── nature/              # Standard trees, stealth forest trees, gold/stone, berries, wildlife, relics
├── textures/                # Optional shared atlases / team-color masks (if not embedded in .glb)
└── audio/                   # Optional pack-local SFX overrides (non-blocking if omitted)
```

### 2.2 `pack_manifest.json` Schema

Top-level required fields:

| Field | Type | Required | Description |
| :--- | :--- | :---: | :--- |
| `contract_version` | `string` | Yes | Must be `"1.0"` for this specification. |
| `pack_id` | `string` | Yes | Lowercase slug (`^[a-z0-9_-]+$`), e.g., `"aoa_whitebox_v1"`. |
| `display_name` | `string` | Yes | Human-readable pack title. |
| `license` | `string` | Yes | `"CC-BY-4.0"` or `"CC0-1.0"` (per project data/art license policy). |
| `authors` | `string[]` | Yes | Non-empty list of creator/team names. |
| `attribution` | `string` | Yes | Attribution string shown in client credits (may be `""` only for `CC0-1.0`). |
| `asset_root` | `string` | Yes | Relative path prefix for model paths (e.g., `"models"` or `"."`). |
| `lod_distances` | `number[3]` | Yes | Camera-to-object switch thresholds in meters/tiles, default `[25.0, 60.0, 120.0]` (`LOD0 < 25m`, `LOD1 < 60m`, `LOD2 < 120m`, cull/impostor beyond). |
| `team_color_mode` | `string` | Yes | `"mask_texture"` or `"uv_region"`. |
| `entries` | `object` | Yes | Map from canonical `asset_id` to entry descriptor object. |

Each `entries[asset_id]` object:

| Field | Type | Required | Description |
| :--- | :--- | :---: | :--- |
| `category` | `string` | Yes | One of `"unit"`, `"naval"`, `"building"`, `"wall"`, `"nature"`, `"prop"`. |
| `glb_path` | `string` | Yes | Path relative to `asset_root` (e.g., `"units/infantry_spearman.glb"`). |
| `footprint_tiles` | `number[2]` | Yes | Logical `[width, height]` in fine tiles (`1.0` for units, `[4, 4]` for TC, `[1, 1]` for wall segment, `[4, 1]` for gate, etc.). |
| `scale` | `number` | Yes | Uniform visual scale multiplier (must be `1.0` when authored directly in `1 unit = 1m = 1 fine tile`; `> 0.0`). |
| `sockets` | `string[]` | Yes | List of `socket_*` empty transform node names present in the glTF hierarchy (`[]` if none). |
| `animations` | `object` | Yes | Map of canonical clip name -> `{ "clip": string, "loop": bool, "hit_frame"?: number, "release_frame"?: number }`. (`{}` for static props). |

### 2.3 Example `pack_manifest.json`

```json
{
  "contract_version": "1.0",
  "pack_id": "aoa_whitebox_v1",
  "display_name": "Age of Agents Reference Whitebox Pack",
  "license": "CC0-1.0",
  "authors": ["aoa-rts-v2 Contributors"],
  "attribution": "Public Domain (CC0-1.0) reference pack for aoa-rts-v2.",
  "asset_root": "models",
  "lod_distances": [25.0, 60.0, 120.0],
  "team_color_mode": "mask_texture",
  "entries": {
    "unit.spearman": {
      "category": "unit",
      "glb_path": "units/spearman.glb",
      "footprint_tiles": [1.0, 1.0],
      "scale": 1.0,
      "sockets": ["socket_weapon_r", "socket_shield", "socket_head", "socket_torch"],
      "animations": {
        "idle": { "clip": "idle", "loop": true },
        "walk": { "clip": "walk", "loop": true },
        "run": { "clip": "run", "loop": true },
        "attack_melee": { "clip": "attack_melee", "loop": false, "hit_frame": 0.45 },
        "attack_torch": { "clip": "attack_torch", "loop": false, "release_frame": 0.60 },
        "brace": { "clip": "brace", "loop": true },
        "hit": { "clip": "hit", "loop": false },
        "death": { "clip": "death", "loop": false }
      }
    },
    "building.town_center": {
      "category": "building",
      "glb_path": "buildings/town_center.glb",
      "footprint_tiles": [4.0, 4.0],
      "scale": 1.0,
      "sockets": ["socket_banner", "socket_muzzle", "socket_garrison_0", "socket_garrison_1"],
      "animations": {}
    }
  }
}
```

### 2.4 Canonical `asset_id` Namespace

Packs should provide entries for the core v1.0 universal roster (with graceful client fallback to category whitebox primitives if an optional/mod entry is missing):

- **Units (`unit.*`)**: `unit.villager`, `unit.scout`, `unit.spearman`, `unit.man_at_arms`, `unit.archer`, `unit.crossbowman`, `unit.handcannoneer`, `unit.horseman`, `unit.knight`, `unit.monk`, `unit.battering_ram`, `unit.siege_tower`, `unit.mangonel`, `unit.springald`, `unit.trebuchet`, `unit.bombard`, `unit.trader`
- **Naval (`naval.*`)**: `naval.fishing_boat`, `naval.trade_ship`, `naval.transport_ship`, `naval.arrow_ship`, `naval.demolition_ship`, `naval.war_galley`
- **Buildings (`building.*`)**: `building.town_center`, `building.house`, `building.farm`, `building.mill`, `building.lumber_camp`, `building.mining_camp`, `building.barracks`, `building.archery_range`, `building.stable`, `building.siege_workshop`, `building.blacksmith`, `building.market`, `building.monastery`, `building.university`, `building.dock`, `building.outpost`, `building.keep`, `building.landmark_feudal`, `building.landmark_castle`, `building.landmark_imperial`, `building.wonder`
- **Walls (`wall.*`)**: `wall.palisade_segment`, `wall.palisade_gate`, `wall.stone_segment`, `wall.stone_gate`, `wall.stone_tower`, `wall.stone_ramp`
- **Nature & Objectives (`nature.*`)**: `nature.tree_standard`, `nature.tree_stealth_forest`, `nature.berry_bush`, `nature.gold_mine`, `nature.stone_mine`, `nature.sheep`, `nature.deer`, `nature.deer_carcass`, `nature.boar`, `nature.fish_shore`, `nature.fish_deep`, `nature.relic`, `nature.sacred_site`, `nature.trade_post`

---

## 3. Coordinate Space, Origin & AoE4 Tile-Footprint Scale

1. **Coordinate Convention**:
   - Standard `glTF 2.0` right-handed Y-up: **`+Y` = Up**, **`+Z` = Forward** (facing direction of units/ships/gates/siege), **`+X` = Model Left** (viewer's right when looking toward `-Z`).
   - **Metric = Logical Fine Tile**: **`1.0 glTF unit = 1.0 meter = 1 logical fine tile`** (aligned 1:1 with `AOA_MAX_MAP_DIM = 256` and the 5-tier AoE4 square map sizes: `104×104` Micro, `128×128` Small, `160×160` Medium, `192×192` Large, `256×256` Gigantic).
2. **Origin Placement**:
   - Root node transform at `(0, 0, 0)` with identity rotation and scale `[1, 1, 1]`.
   - **`y = 0.0` is the ground/waterline contact plane**: feet, wheels, building foundations, and wall bases rest on `y = 0.0`. Foundations may optionally extend downward to `y = -0.5` as subterranean skirts to avoid floating on slopes/ramps.
   - Horizontal center `(x = 0, z = 0)` sits at the exact center of the `[footprint_tiles[0], footprint_tiles[1]]` bounding box.
3. **Exact Tile-Footprint Alignment (AoE4 Proportions)**:

| Asset Type | `footprint_tiles [W, H]` | Mesh Bounds (`X × Z`, meters) | Notes |
| :--- | :---: | :---: | :--- |
| **Town Center (TC)** | `[4, 4]` | `<= 3.9 × 3.9` | Core anchor; `0.05m` inset avoids z-fighting on adjacent roads/walls |
| **House / Farm** | `[2, 2]` | `<= 1.9 × 1.9` | Spatial-grid-only in `AoaActorObs` (no entity slot); Farm height `<= 0.4m` |
| **Mill / Lumber / Mining Camp / Outpost** | `[2, 2]` or `[3, 3]` | Matches `data/` rule table | Outpost `[2, 2]`, resource drop-offs `[2, 2]` |
| **Barracks / Archery Range / Stable / Siege Workshop / Blacksmith / Market / Monastery / University / Dock** | `[3, 3]` or `[4, 4]` | `<= (W-0.1) × (H-0.1)` | Dock spans shore-to-water transition (`+Z` faces water) |
| **Keep / Landmarks / Wonder** | `[4, 4]` (or `[5, 5]` Wonder) | `<= (W-0.1) × (H-0.1)` | Wonder silhouette clearly distinct for Victory tracking |
| **Wood / Stone Wall Segment** | `[1, 1]` | `1.0 × 1.0` seamless tiling | Connects seamlessly along X/Z and diagonals (`AOA_WALL_DIRS = 8`) |
| **Stone Wall Tower / Wall Ramp** | `[1, 1]` / `[2, 2]` | Flush at `y = wall_top_height` | `wall_top_height = 2.5m` (`layer_wall_top` alignment) |
| **Palisade / Stone Gate** | `[4, 1]` (or `[1, 4]`) | `4.0 × 1.0` | Center clearway `>= 2.2m` wide when `TOGGLE_GATE` is open |
| **Standard Infantry / Villager / Monk** | `[1, 1]` | Radius `~0.35m`, Height `~1.7–1.9m` | Proportional to `4×4` TC & `1m` tile |
| **Cavalry / Scout / Knight** | `[1, 1]` | Width `~0.7m`, Length `~1.6m` | `+Z` forward along horse body |
| **Siege (Ram / Mangonel / Trebuchet / Bombard)** | `[1, 1]` or `[2, 2]` | Width `~1.2–1.8m` | Siege Tower height matches `wall_top_height = 2.5m` |
| **Naval Vessels** | `[1, 1]` to `[2, 3]` | Waterline at `y = 0.0` | Hull keel may extend to `y = -0.6m` |

---

## 4. Standard Skeleton & Bone Naming

All rigged models **must** use clean lowercase `snake_case` bone names with a single root bone at origin `(0, 0, 0)`. This allows shared Godot 4 animation retargeting, procedural look-at/aiming, and effortless asset pack swapping.

### 4.1 Humanoid Skeleton (Infantry, Ranged, Villager, Monk, Mounted Rider)

Required core hierarchy:

```text
root
└── pelvis
    ├── spine_01
    │   └── spine_02
    │       └── chest
    │           ├── neck
    │           │   └── head
    │           ├── clavicle_l -> upperarm_l -> lowerarm_l -> hand_l
    │           └── clavicle_r -> upperarm_r -> lowerarm_r -> hand_r
    ├── thigh_l -> calf_l -> foot_l
    └── thigh_r -> calf_r -> foot_r
```

- Optional extensions (non-breaking): `toe_l`, `toe_r`, `weapon_bone_r`, `cape_01..03`.
- Whitebox M2 rigs may omit `clavicle_l/r` only if `upperarm_l/r` parents directly to `chest`, though full hierarchy is strongly recommended.

### 4.2 Cavalry & Mount Skeleton

Mounted units use either a combined skeleton or a mount skeleton hosting `mount_rider_anchor` (or `socket_rider`) for a standard humanoid rider:

- `mount_root`
- `mount_spine_01`
- `mount_neck`
- `mount_head`
- `mount_rider_anchor` (transform positioned at saddle seat)
- Optional leg chains: `mount_thigh_fl/fr/rl/rr`, `mount_shin_fl/fr/rl/rr`, `mount_hoof_fl/fr/rl/rr`, `mount_tail_01`.

### 4.3 Siege & Naval Skeletons

- **Siege (`battering_ram`, `siege_tower`, `mangonel`, `springald`, `trebuchet`, `bombard`)**:
  - `chassis_root`
  - `wheel_fl`, `wheel_fr`, `wheel_rl`, `wheel_rr` (rotation around local X axis as vehicle moves)
  - `arm_pivot` (throwing arm / winch / barrel elevation / ram beam / siege tower drawbridge)
- **Naval (`fishing_boat`, `trade_ship`, `transport_ship`, `arrow_ship`, `demolition_ship`, `war_galley`)**:
  - `hull_root` (pitch/roll bobbing)
  - `sail_01` (optional `sail_02` for multi-masted vessels)
  - `rudder` (yaw deflection tied to ship turning inertia)

---

## 5. Attachment Sockets / Hardpoints

Sockets are empty transform nodes (`glTF` nodes without mesh data, or Godot `BoneAttachment3D` targets) prefixed strictly with **`socket_`** and oriented with `+Z` forward / `+Y` up in socket-local space.

| Socket Name | Valid Categories | Purpose |
| :--- | :--- | :--- |
| `socket_weapon_r` | Humanoid units | Primary right-hand weapon (sword, spear, bow, crossbow, staff, pickaxe) |
| `socket_weapon_l` | Humanoid units | Off-hand tool / arrow / secondary weapon |
| `socket_shield` | Infantry / Cavalry | Left-forearm shield mount |
| `socket_back` | Humanoid units | Quiver, stowed shield, or Pro Scouts slung bow/pack |
| `socket_head` | Humanoid units | Helmet / crown / status indicator anchor |
| `socket_muzzle` | Ranged / Siege / Towers / TC / Ships | Arrow, bolt, stone, cannonball, or Boiling Oil VFX emission point |
| `socket_torch` | Non-siege units | Torch attachment when executing `ATTACK_TARGET` against buildings/siege |
| `socket_relic` | Monk / Monastery / Relic Pedestal | Held Relic visual (`AOA_VERB_GATHER_OR_INTERACT` / `CONVERT_WOLOLO`) |
| `socket_banner` | Buildings / TC / Landmarks / Cavalry | Faction pennant / rally flag / Sacred Site banner |
| `socket_rider` | Mounts | Saddle anchor where mounted rider pelvis/root attaches |
| `socket_garrison_0` .. `socket_garrison_3` | Outpost / TC / Keep / Transport Ship | Arrow-slit / Man-the-Sails garrison defender slots (`garrison_or_cargo_ratio`) |
| `socket_carry_carcass` | Scout | Shoulder/saddle anchor for **Pro Scouts** carried deer carcass |

---

## 6. Standard Animation State Machine Clips

Animation clip names in `pack_manifest.json` must map cleanly to the canonical state names below so `client_godot/` can drive animations directly from simulation entity state (`AoaActorObs` / internal GDExtension state).

### 6.1 Core Locomotion & Combat Clips

| Canonical Clip | Loop | Expected By | Description & Event Markers |
| :--- | :---: | :--- | :--- |
| `idle` | `true` | All animated units/ships | Standing / breathing / idle bob |
| `walk` | `true` | Land units | Standard patrol/economy movement speed |
| `run` | `true` | Land units | Combat move / sprint speed |
| `attack_melee` | `false` | Melee units | Melee strike; requires `hit_frame` (`0.0..1.0` normalized time) |
| `attack_ranged` | `false` | Ranged units / Siege / Ships | Bow/gun/siege release; requires `release_frame` (`0.0..1.0`) |
| `attack_torch` | `false` | Non-siege units | Torch throw vs buildings/siege; requires `release_frame` (`0.0..1.0`) |
| `hit` | `false` | Units | Optional brief flinch reaction |
| `death` | `false` | Units / Naval / Siege | Collapse / sink animation (stays on last frame before fade-out) |

### 6.2 AoE4-Specific Mechanic Clips

| Canonical Clip | Loop | Expected By | Description & Event Markers |
| :--- | :---: | :--- | :--- |
| `charge` | `true` | Cavalry (Heavy/Light) | Couched lance / high-speed charge (`charge_or_bracing_state == 0.66`) |
| `brace` | `true` | Spearmen | Anti-cavalry spear brace stance (`charge_or_bracing_state == 0.66`) |
| `stunned` | `true` | Cavalry | `2.5s` stagger after hitting braced spears (`charge_or_bracing_state == 1.0`) |
| `gather_food` | `true` | Villager | Berry/farm/carcass harvesting loop |
| `gather_wood` | `true` | Villager | Tree chopping (`hit_frame` optional for chop VFX) |
| `gather_mine` | `true` | Villager | Gold/stone pickaxe mining (`hit_frame` optional for spark VFX) |
| `build` | `true` | Villager / Infantry (field siege) | Hammering blueprint / constructing Battering Ram or Siege Tower |
| `repair` | `true` | Villager | Repairing structures/walls/siege (`AOA_VERB_REPAIR`) |
| `pack` | `false` | Trebuchet / Mangonel / Bombard | Transition from deployed to mobile (`siege_pack_state == 0.5`) |
| `unpack` | `false` | Trebuchet / Mangonel / Bombard | Transition from mobile to deployed (`siege_pack_state == 0.5`) |
| `idle_packed` | `true` | Packable siege | Idle in mobile/packed posture (`siege_pack_state == 0.0`) |
| `idle_unpacked` | `true` | Packable siege | Idle in deployed/firing posture (`siege_pack_state == 1.0`) |
| `convert_wololo` | `true` | Monk (holding Relic) | AoE conversion channel (`AOA_VERB_CONVERT_WOLOLO`) |
| `heal` | `true` | Monk | Friendly healing channel (`AOA_VERB_USE_UNIT_ABILITY`) |
| `carry_carcass` | `true` | Scout | Movement/idle override while carrying deer (`Pro Scouts`) |
| `carry_relic` | `true` | Monk | Movement/idle override while carrying Relic |
| `garrison_fire` | `false` | Garrisoned defenders / Ships | Quick firing anim at `socket_garrison_*` (`release_frame` optional) |
| `sail_idle` | `true` | Naval | Waterline idle sway |
| `sail_move` | `true` | Naval | Forward cruise with rudder/sail trim |

### 6.3 Normalized Event Markers

For one-shot combat/action clips, `pack_manifest.json` specifies normalized `[0.0, 1.0]` timestamps:
- **`hit_frame`**: Moment of melee weapon contact / mining spark / wood chop impact (used to sync VFX & SFX; simulation damage timing remains strictly deterministic in `core/`).
- **`release_frame`**: Moment an arrow, bolt, torch, or siege projectile leaves `socket_muzzle`.

---

## 7. LOD & Mesh Conventions

### 7.1 Node Naming

- Mesh nodes should follow `<asset_name>_LOD0`, `<asset_name>_LOD1`, `<asset_name>_LOD2`.
- **Single-mesh fallback**: If a whitebox or simple prop contains only one mesh node without an `_LOD*` suffix (or only `_LOD0`), the Godot loader uses it across all distances up to the cull threshold.
- Distance defaults in `pack_manifest.json`: `lod_distances: [25.0, 60.0, 120.0]` meters.

### 7.2 Recommended Triangle Budgets (Per Instance)

| Tier | `LOD0` (`< 25m`) | `LOD1` (`25–60m`) | `LOD2` (`60–120m`) | Notes |
| :--- | :---: | :---: | :---: | :--- |
| **Standard Unit (Infantry/Villager)** | `800 – 2,500` tris | `350 – 900` tris | `120 – 300` tris | Whitebox M2: `150 – 600` tris |
| **Cavalry / Siege / Naval** | `1,500 – 4,500` tris | `600 – 1,800` tris | `200 – 600` tris | Keep wheel/sail sub-parts merged in `LOD2` |
| **Standard Building / Wall / Gate** | `1,000 – 4,000` tris | `400 – 1,500` tris | `150 – 450` tris | Minimize draw calls (1–2 materials max) |
| **TC / Keep / Landmark / Wonder** | `3,000 – 8,000` tris | `1,200 – 3,000` tris | `400 – 1,000` tris | Landmark silhouettes remain legible at `LOD2` |
| **Nature / Tree / Mine / Resource** | `200 – 1,200` tris | `100 – 450` tris | `30 – 150` tris | Instanced via `MultiMeshInstance3D` |

---

## 8. Materials & Team-Color Masking

1. **PBR Pipeline (`glTF 2.0` `pbrMetallicRoughness`)**:
   - **Base Color (`_albedo`)**: sRGB texture or flat material factor.
   - **Normal Map (`_normal`)**: Optional in M2 whitebox; OpenGL (`+Y` green channel) tangent-space normal map per `glTF 2.0` spec.
   - **ORM Packed Texture (`_orm`)**: Linear-space channel packing:
     - **`R` = Ambient Occlusion**
     - **`G` = Roughness**
     - **`B` = Metallic**
   - Unlit/emissive accents (e.g., Wololo conversion glow, torch flame core, Boiling Oil) use standard `emissiveFactor` / `emissiveTexture`.
2. **Team-Color Masking (8 Player Slots, `AOA_MAX_PLAYERS = 8`)**:
   - **Mode 1 — `"mask_texture"` (Recommended)**:
     - Either the Base Color texture's alpha channel (for opaque geometry with `alphaMode = OPAQUE`, ignoring alpha for transparency) **or** a dedicated grayscale `<model>_mask.png` next to the `.glb` / inside textures.
     - Mask value `0.0` = original material albedo; `1.0` = 100% faction tint color (applied by the client shader across the 8 player slot colors + neutral gray/white).
   - **Mode 2 — `"uv_region"` (Whitebox-Friendly Alternative)**:
     - Specific material slot named `mat_team_color` (or UV island region `[0.0..0.25, 0.0..0.25]`) replaced/tinted directly with the player slot's faction color, ideal for untextured M2 whitebox primitives.
3. **Stealth Forest Visual Hook**:
   - Client shaders support translucency/desaturation overlay on `unit.*` and `nature.tree_stealth_forest` when an entity's `state_special_flag` indicates Stealth Forest concealment. No extra mesh geometry is required from the asset pack.

---

## 9. Licensing & M2 Automated Validation Checklist

### 9.1 Licensing & IP Compliance

- All packs distributed in or compatible with `aoa-rts-v2` must carry **`CC-BY-4.0`** or **`CC0-1.0`** in `pack_manifest.json` with matching `LICENSE.txt` and `ATTRIBUTION.md`.
- All unit, building, and civilization names, silhouettes, heraldry, and audio must use **original historical naming and original modeling** (no ripped commercial assets or trademarked iconography).

### 9.2 Validation Checklist (Enforced by `tools/` Validator in M2)

The M2 pack validator (`tools/`) will reject or warn on packs failing these checks:

1. **Manifest Integrity**: Valid JSON matching `contract_version == "1.0"`, non-empty `pack_id`, valid `license` (`"CC-BY-4.0"` or `"CC0-1.0"`), `lod_distances` strictly ascending (`d0 < d1 < d2`), and `team_color_mode` in `{"mask_texture", "uv_region"}`.
2. **File & Path Resolution**: Every `entries[id].glb_path` resolves under `asset_root` inside the pack directory (no `..` path traversal, case-exact filename match across Linux/macOS/Windows).
3. **glTF 2.0 Conformance**: Valid `glTF 2.0` binary/text structure, `Y`-up orientation, ground contact within tolerance (`min_y` near `0.0`), and bounding box within `footprint_tiles` + `0.25m` overhang margin for buildings/walls.
4. **Skeleton & Socket Verification**: Every declared `socket_*` in `sockets` exists in the glTF node tree; rigged units contain required `root` / `pelvis` / `head` / limb bones.
5. **Animation Clip Verification**: Every clip declared in `animations` exists in the glTF `animations` array, and `hit_frame` / `release_frame` values (if present) lie within `[0.0, 1.0]`.
6. **Material & Budget Checks**: `pbrMetallicRoughness` materials present, triangle counts reported per LOD tier, and `team_mask` / `mat_team_color` present for team-colored categories (`unit`, `naval`, `building`, `wall`).
