# `aoa_capi_v1.h` 逐字段评审草案（`docs/CAPI_V1_SPEC.md`）

> **Status: FROZEN v1.0 — Locked for M0–M6+**  
> **日期**：2026-12-31（已合入全量 AoE4 机制、五档地图尺寸、20M–25M 显存账与 4 处草案勘误）  
> **对应架构基准**：[`docs/ARCHITECTURE_V2.md`](ARCHITECTURE_V2.md)  
> **设计原则**：零动态形状、零变长循环、零作弊泄露、三端 ABI 对齐（C99 导出）、联机推迟但内核确定性常驻、v1.1 非对称文明与大模型扩容零改 ONNX 契约。

---

## 1. ABI 版本、时钟、五档地图尺寸与全局维度常量

| 常量名 | 值 | 说明 |
| :--- | :---: | :--- |
| `AOA_CAPI_VERSION_MAJOR` / `MINOR` | `1` / `0` | 主版本变更视为破坏二进制/张量契约 |
| `AOA_TICK_HZ` | `16` | 仿真固定逻辑帧率（`62.5 ms/tick`） |
| `AOA_AI_STEP_TICKS` | `8` | AI 决策周期（`0.5 s` / 步，`120 eAPM`） |
| `AOA_AI_CMD_DELAY_TICKS` | `4` | 固定提交延迟（`K = 4 ticks = 250 ms`，观察于 `T`，生效于 `T + 4`） |
| `AOA_MAX_PLAYERS` | `8` | 最大阵营槽位（`p ∈ [0, 7]`） |
| `AOA_MAX_MAP_DIM` | `256` | 最大逻辑地图边长（细格 `256×256`，1:1 对齐原版 AoE4 Gigantic） |
| `AOA_SPATIAL_GRID_DIM` | `64` | 粗网格边长（固定 `1 粗格 = 4×4 细格`，零拉伸） |
| `AOA_SUBTILE_DIM` | `4` | 每粗格内部子格边长（`4×4 = 16` 个子格） |
| `AOA_FINE_PATCH_DIM` | `6` | Stage 3 局部精细补丁边长（中心 `4×4` 目标 + 四周各 `1` 格光晕） |
| `AOA_ACTOR_SPATIAL_CH` | **`48`** | Actor 空间网格通道数（`uint8`，`CHW`，`192 KiB/帧`） |
| `AOA_FINE_PATCH_CH` | `12` | Stage 3 局部补丁通道数（`uint8`，`CHW`，`432 B`） |
| `AOA_MAX_ENTITIES` | `448` | **统一静态实体槽上限**（1v1 与多人共用同一 ONNX shape） |
| `AOA_ENTITY_FEAT_DIM` | **`44`** | 单实体语义特征维度（`fp16` 存储，`38.5 KiB/帧`） |
| `AOA_GLOBAL_FEAT_DIM` | `96` | Actor 全局状态向量维度（`float32`，含 `civ_trait_vector[16]` 与奇观倒计时） |
| `AOA_PRIV_SPATIAL_CH` | `24` | 特权 Critic 无迷雾空间网格通道数（`uint8`，`CHW`，`96 KiB/帧`） |
| `AOA_PRIV_GLOBAL_DIM` | `32` | 特权 Critic 每阵营汇总向量维度（`8 × 32` `float32`） |
| `AOA_AUX_TARGET_DIM` | `32` | 训练期 AlphaStar 辅助表征监督目标维度（`float32`） |
| `AOA_CATALOG_ATTR_DIM` | `32` | 候选目录条目语义属性向量维度（`float32`） |
| `AOA_MAX_BUILD_SLOTS` | `32` | 建筑/墙体/奇观/战地攻城建造目录最大候选数（Option B 双线性打分） |
| `AOA_MAX_TRAIN_SLOTS` | `32` | 兵种/船只训练目录最大候选数 |
| `AOA_MAX_TECH_SLOTS` | `64` | 科技/时代升级目录最大候选数 |
| `AOA_NUM_VERBS` | **`24`** | 动作动词枚举总数（`0..23`） |
| `AOA_NUM_FORMATIONS` | **`4`** | 阵型总数（Line / Spread / Box / Wedge） |
| `AOA_MARKET_OPS` | **`6`** | 市场买卖操作数（买/卖 粮/木/石） |
| `AOA_NUM_ENTITY_CLASSES` | `24` | `TYPE_IN_AREA` 兵种/职能粗类数（语义归类） |
| `AOA_NUM_AREA_RADII` | `4` | `TYPE_IN_AREA` 框选半径档位（粗格半径：`1, 2, 4, 8`） |
| `AOA_NUM_CONTROL_GROUPS` | `10` | 编队槽位（`0..9`） |
| `AOA_WALL_DIRS` | `8` | 连续城墙方向（E/NE/N/NW/W/SW/S/SE） |
| `AOA_WALL_MAX_LEN` | `16` | 单条 `BUILD_WALL` 指令最大连续长度（`1..16` 细格） |

### 1.1 原版 AoE4 五档标准地图尺寸对齐表（零拉伸左上角对齐）

| 档位名 | 细格尺寸 `W × H` | 粗格映射 `[0..W/4-1, 0..H/4-1]` | 原版人数 | 说明 |
| :--- | :---: | :---: | :---: | :--- |
| **Micro** | **`104 × 104`** | `26 × 26` | 2（1v1） | **1v1 默认训练/遭遇战主力尺寸** |
| **Small** | **`128 × 128`** | `32 × 32` | 4（2v2） | 1v1 大图与 2v2 混训 |
| **Medium** | `160 × 160` | `40 × 40` | 6（3v3） | 海陆中图 / 3v3 |
| **Large** | `192 × 192` | `48 × 48` | 8（4v4） | 4v4 常规图 |
| **Gigantic** | **`256 × 256`** | `64 × 64` | 8（巨图） | `AOA_MAX_MAP_DIM` 硬上限 |

- 所有尺寸均为 `4` 的倍数；建筑/射程比例对齐原版（TC `4×4`、房屋/农田 `2×2`、弓手 `5`、长弓 `7`、巨石投石机 `15–16`）。
- 未占满 `64×64` 的越界区域 `Ch 0 (in_bounds) = 0`，其余通道置 `0`，Stage 2/3 掩码强制禁止选中。

**8 人确定性错峰调度公式（协议硬约束）**：
- 玩家槽位 `p ∈ [0, 7]` 仅在 **`tick % AOA_AI_STEP_TICKS == p`** 的逻辑帧触发 `aoa_get_actor_obs()` 观测与三段推理；
- 产出的 `AoaAiAction` 必须打上 **`exec_tick = tick + AOA_AI_CMD_DELAY_TICKS`**（`T + 4`），训练、单机、`.aoarep` 回放与未来联机房主广播完全一致。

---

## 2. Actor 空间网格 48 通道表（`uint8`，`CHW [48][64][64]` = `192 KiB/帧`）

所有数量/密度均以 `4×4 = 16` 个细格聚合为 1 个粗格；量化统一为线性 `clamp(round(x / max * 255), 0, 255)`，除非另行注明。**严格按当前阵营（含盟友共享视野）战争迷雾裁剪**；隐身森林中的敌方单位若无林内视野则不计入 Ch `38–41`。

### 地形与自然生态（`0..14`）
| 通道 | 名称 | 量化公式 / 编码含义 | 迷雾规则 |
| :---: | :--- | :--- | :--- |
| `0` | `in_bounds` | 有效格内含细格比例（`0..255`） | 恒可见 |
| `1` | `fog_state` | `0`=未探索，`127`=已探索不可见，`255`=当前可见 | 恒可见 |
| `2` | `terrain_height` | 相对海拔 `[0..7]` → `0..255` | 探索后可见 |
| `3` | `walkable_land_ratio` | 可通行陆地细格占比（含浅滩） | 探索后可见 |
| `4` | `water_shallow_ratio` | 浅水（渡河/浅滩交互）占比 | 探索后可见 |
| `5` | `water_deep_ratio` | 深水（仅船可通）占比 | 探索后可见 |
| `6` | `coast_buildable_ratio` | 可建码头海岸细格占比 | 探索后可见 |
| `7` | `cliff_ratio` | 不可通行悬崖细格占比 | 探索后可见 |
| `8` | `ramp_ratio` | 高地坡道可通行细格占比 | 探索后可见 |
| `9` | `forest_density` | 普通可砍伐森林剩余木储量密度（cap `16×300`） | 探索后动态更新 |
| `10` | `stealth_forest_mask` | **【新增】隐身森林（Stealth Forest）细格占比** | 探索后可见 |
| `11` | `food_berry_hunt_density` | 浆果/羊/活跃鹿群/野猪食物密度 | 探索后更新（动物移动需可见） |
| `12` | `fish_deep_shore_carcass` | **【新增】浅岸鱼(`85`)/深海鱼(`170`)/可扛鹿尸(`255`)标记与储量** | 探索后动态更新 |
| `13` | `gold_density` | 金矿剩余储量密度 | 探索后可见 |
| `14` | `stone_density` | 石矿剩余储量密度 | 探索后可见 |

### 建筑、城墙与影响力光环（`15..25`）
| 通道 | 名称 | 量化公式 / 编码含义 | 迷雾规则 |
| :---: | :--- | :--- | :--- |
| `15` | `self_farm_ratio` | 己方农田占用比例（农田只进网格不进实体槽） | 己方可见 |
| `16` | `wall_segment_self` | 己方木墙/石墙段占位比例（满血折算） | 己方可见 |
| `17` | `wall_segment_ally` | 盟友墙段占位比例 | 盟友共享可见 |
| `18` | `wall_segment_enemy` | 敌方墙段最后目击占位比例 | 探索后最后目击 |
| `19` | `wall_top_occupied_self` | 己方墙顶驻扎单位密度（cap `16`） | 己方可见 |
| `20` | `wall_top_occupied_enemy` | 敌方墙顶当前可见单位密度（cap `16`） | 仅当前可见 |
| `21` | `gate_self_ally_open` | 己方/盟友城门开关态（`0`=无，`127`=关/锁，`255`=开） | 己/盟可见 |
| `22` | `house_self_ratio` | 己方房屋占位比例（房屋只进网格不进实体槽） | 己方可见 |
| `23` | `house_other_ratio` | 盟友/敌方房屋占位比例（敌方最后目击） | 探索后最后目击 |
| `24` | `influence_aura_self` | **【新增】己方建筑影响力光环覆盖强度（预留 v1.1 非对称文明）** | 己方可见 |
| `25` | `in_progress_blueprint` | 己方在建蓝图/已排单城墙/奇观在建占位比例 | 己方可见 |

### 己方经济与兵力（`26..35`）
| 通道 | 名称 | 量化公式 / 编码含义 | 迷雾规则 |
| :---: | :--- | :--- | :--- |
| `26` | `self_vil_food_wood` | 己方正在采集粮/木的稳定农民密度（cap `16`） | 己方可见 |
| `27` | `self_vil_gold_stone` | 己方正在采集金/石的稳定农民密度（cap `16`） | 己方可见 |
| `28` | `self_vil_idle_build` | 己方空闲/建造/维修中农民密度（cap `16`） | 己方可见 |
| `29` | `self_infantry_density` | 己方步兵密度（cap `24`） | 己方可见 |
| `30` | `self_ranged_density` | 己方远程兵密度（cap `24`） | 己方可见 |
| `31` | `self_cavalry_density` | 己方骑兵密度（cap `24`） | 己方可见 |
| `32` | `self_siege_monk_density` | 己方攻城器/僧侣/侦察密度（cap `12`） | 己方可见 |
| `33` | `self_naval_density` | 己方船只密度（含渔/商/战/运兵，cap `12`） | 己方可见 |
| `34` | `self_building_hp_ratio` | 己方非农田/非房屋核心建筑（含奇观）血量密度 | 己方可见 |
| `35` | `self_tower_tc_threat` | 己方箭塔/城堡/石墙塔/TC 火力覆盖热度 | 己方可见 |

### 盟友、敌军与战场威胁（`36..47`）
| 通道 | 名称 | 量化公式 / 编码含义 | 迷雾规则 |
| :---: | :--- | :--- | :--- |
| `36` | `ally_military_density` | 盟友陆海总兵力密度（cap `24`） | 盟友共享可见 |
| `37` | `ally_building_density` | 盟友建筑/码头占位密度 | 盟友共享可见 |
| `38` | `enemy_vil_visible` | 敌方当前可见（非隐身）农民密度（cap `16`） | 仅当前可见 |
| `39` | `enemy_mil_land_visible` | 敌方当前可见（非隐身）陆军密度（cap `24`） | 仅当前可见 |
| `40` | `enemy_naval_visible` | 敌方当前可见船只密度（cap `12`） | 仅当前可见 |
| `41` | `enemy_last_seen_decay` | 敌方单位最后目击衰减热度（`255`=此刻可见，半衰期 `30s`） | 探索后更新 |
| `42` | `enemy_building_seen` | 敌方建筑最后目击占位密度（含地标/奇观/TC/码头） | 探索后最后目击 |
| `43` | `enemy_tower_tc_threat` | 已目击敌方箭塔/城堡/石墙塔/TC 射程威胁热度 | 探索后最后目击 |
| `44` | `under_attack_heat` | 己方/盟友最近 `8s` 受击告警热度 | 己/盟可见 |
| `45` | `boiling_oil_wololo_aoe_threat` | **【新增】活跃沸油范围 / 招降发光圈 / 非追踪攻城弹着区威胁热度** | 当前可见 |
| `46` | `sacred_relic_trade_marker` | 圣物(`85`)/中立贸易站(`170`)/圣地(`255`)标记 | 探索后可见（圣物移动需当前可见） |
| `47` | `control_zone_self` | 己方占领圣地/前沿视野控制度 | 己/盟可见 |

> **注**：Ch `26–28` 专门承接稳定采集农民的精细分布，使 `448` 实体槽截断把后方稳定采集农民降到 Tier 4 时，AI 仍能精准看清经济分布并用 `TYPE_IN_AREA` 调度。

---

## 3. Stage 3 局部精细子格补丁 12 通道表（`uint8`，`CHW [12][6][6]` = `432 B`）

当 Stage 2 选定粗格 `(cx, cy)` 后，由 `aoa_extract_fine_patch()` 实时切片 **`[4*cx - 1 .. 4*cx + 4, 4*cy - 1 .. 4*cy + 4]`**（越界光晕填 `0`），彻底解决“盲选 `4×4` 子格”。

| 通道 | 名称 | 编码 |
| :---: | :--- | :--- |
| `0` | `in_bounds_and_visible` | `0`=越界或未探索，`127`=已探索不可见，`255`=当前可见 |
| `1` | `terrain_walkable` | `255`=陆地可建造平地，`127`=坡道/浅滩，`0`=悬崖/深水 |
| `2` | `water_depth` | `0`=陆地，`127`=浅水，`255`=深水 |
| `3` | `coast_adjacency` | 是否邻接深/浅水且可建码头（`0/255`） |
| `4` | `tree_or_resource_block` | `0`=空，`64`=普通树，`127`=隐身森林，`170`=金/石/浆果/鹿尸，`212`=浅岸鱼，`255`=深海鱼 |
| `5` | `height_level` | 海拔 `[0..7]` → `0..255` |
| `6` | `building_footprint_self` | 己方建筑/农田/房屋/奇观/在建蓝图占位（`0/255`） |
| `7` | `building_footprint_other` | 盟友/敌方建筑最后目击占位（`0/255`） |
| `8` | `wall_or_gate_self` | `0`=无，`127`=己方墙段，`255`=己方城门/坡道/箭塔 |
| `9` | `wall_or_gate_other` | 敌/盟墙段/城门占位 |
| `10` | `unit_occupancy` | `0`=空，`127`=己方/盟友单位占用，`255`=敌方可见单位占用 |
| `11` | `placement_valid_hint` | 当前 Stage 1/2 上下文下该细格本身是否合法落点（`0/255`，辅助注意） |

---

## 4. 统一静态实体槽 `448 × 44` 语义特征表（`fp16 [448][44]` = `38.5 KiB/帧`）

### 4.1 “纯空间网格” vs “实体槽”精确归属表

| 归属层 | 包含对象 | 说明 |
| :--- | :--- | :--- |
| **纯空间网格（不占实体槽）** | 普通树、隐身森林、金矿、石矿、浆果丛、深/浅鱼群、农田、房屋、普通木/石墙段、投射物/弹道、装饰物 | 由 `48×64×64` 与 `12×6×6` 网格表达 |
| **实体槽（`MAX_ENTITIES = 448`）** | 所有可操作陆/海单位、TC、兵营/靶场/马厩/攻城厂、铁匠铺、大学、修道院、市场、磨坊/伐木/采矿营、码头、箭塔、城堡、地标、**世界奇观（Wonder）**、**石城门（Gate）**、**登墙坡道（Wall Ramp）**、**圣物（Relic）**、**羊（Sheep）**、**鹿/鹿尸（Deer）**、**野猪（Boar）**、**圣地锚点（Sacred Site）**、**中立贸易站（Trade Post）** | 含唯一稳定 `entity_id` |

### 4.2 确定性 4 级优先级截断（超 `448` 槽按 `Tier 1 → 4`、同级按 `entity_id` 升序）

1. **Tier 1（绝不丢弃）**：己方地标、奇观、TC、码头、攻城器、僧侣、运兵船、石城门、登墙坡道、空闲农民、当前正在建造/维修的农民；
2. **Tier 2（前线与战斗核心）**：正在交战/受击/移动中/隐身埋伏/靠近敌军的己方军事单位，以及当前可见的敌方攻城器、僧侣、运兵船、地标、奇观、TC、城堡、码头、石城门；
3. **Tier 3（主力与关键生态）**：当前可见的敌方陆海军主力、敌方生产/经济建筑、己方其余军事单位、已发现圣物、圣地、中立贸易站、靠近侦察兵/农民的羊群/鹿尸/野猪；
4. **Tier 4（优先折叠）**：**稳定采集中且未受击的己方农民**（信息由空间网格 Ch `26–27` 完整保留）、满编后方同类经济建筑、远离战场的野生鹿群。

### 4.3 单实体 44 维语义特征布局（归一化至 `[-1, 1]` 或 `[0, 1]`）

| 索引 | 字段 | 归一化 / 含义 |
| :---: | :--- | :--- |
| `0` | `present` | `1.0`=有效实体，`0.0`=padding 空槽 |
| `1` | `rel_self` | `1.0`=己方 |
| `2` | `rel_ally` | `1.0`=盟友 |
| `3` | `rel_enemy` | `1.0`=敌方 |
| `4` | `rel_neutral` | `1.0`=中立/野外生态（羊/鹿/野猪/圣物/圣地/贸易站） |
| `5` | `faction_slot_norm` | `faction_slot_id / 7.0`（中立为 `0.0`） |
| `6` | `pos_x` | `x / 256.0` |
| `7` | `pos_y` | `y / 256.0` |
| `8` | `layer_land` | 位于陆地层 |
| `9` | `layer_water` | 位于水域层 |
| `10` | `layer_wall_top` | 位于石墙顶层 |
| `11` | `hp_ratio` | `hp / max_hp` |
| `12` | `max_hp_log` | `log1p(max_hp) / log1p(5000)` |
| `13` | `is_unit` | 可移动作战/经济单位 |
| `14` | `is_building` | 建筑/地标/奇观/城门/坡道 |
| `15` | `is_economy_or_vil` | 农民/渔船/商船/贸易车 |
| `16` | `is_military_melee` | 近战兵种标志 |
| `17` | `is_military_ranged` | 远程兵种标志 |
| `18` | `is_cavalry` | 骑兵标签 |
| `19` | `is_siege_or_ram` | 攻城器/冲车/攻城塔标志 |
| `20` | `is_naval` | 船只标签 |
| `21` | `is_monk_or_scout` | 僧侣/侦察兵标志 |
| `22` | `is_gate_or_ramp` | 石城门或登墙坡道（`TOGGLE_GATE`/`CLIMB_WALL` 目标） |
| `23` | `is_resource_or_obj` | 羊/鹿/野猪/圣物/圣地/贸易站 |
| `24` | `atk_norm` | `attack / 120.0` |
| `25` | `range_norm` | `range_tiles / 16.0` |
| `26` | `melee_armor_norm` | `melee_armor / 15.0` |
| `27` | `ranged_armor_norm` | `ranged_armor / 15.0` |
| `28` | `move_speed_norm` | `speed_tiles_per_s / 3.0` |
| `29` | `counter_flags` | 克制位紧凑缩放（反骑/反甲/反建筑/反船 4 bit → `/15.0`） |
| `30` | `build_progress` | 建造完成度（已完工=`1.0`） |
| `31` | `garrison_or_cargo_ratio` | 驻防/运兵船装载（可外射）/携带圣物比例 |
| `32` | `queue_busy_ratio` | 建筑生产/研究队列拥挤度（`min(q, 10) / 10.0`） |
| `33` | `state_idle` | 空闲状态 |
| `34` | `state_gather_or_trade` | 采集/捕鱼/贸易中 |
| `35` | `state_moving` | 移动中 |
| `36` | `state_attacking_or_hit` | 攻击中（含火把投掷）/ 近 `2s` 受击 |
| `37` | `state_special_flag` | 城门开启 / 攻城塔已靠墙 / **单位隐身森林中** / **侦察兵扛鹿或僧侣持圣物** |
| `38` | `control_group_hash` | 所属最高编队槽 `(cg+1)/10.0`（无=`0.0`） |
| `39` | `last_seen_freshness` | 当前可见=`1.0`，敌方最后目击按 `30s` 半衰期衰减 |
| `40` | `charge_or_bracing_state` | **【新增】**`0.0`=常规，`0.33`=冲锋就绪，`0.66`=冲锋中/架枪中，`1.0`=被架枪眩晕（2.5s） |
| `41` | `siege_pack_state` | **【新增】**`0.0`=打包可移动，`0.5`=架设/打包切换中，`1.0`=已架设可开火 |
| `42` | `formation_type_norm` | **【新增】**`0.0`=线阵，`0.33`=散阵，`0.66`=方阵，`1.0`=楔形阵 |
| `43` | `fire_armor_norm` | **【新增】火焰护甲**（抵抗火把/纵火船/沸油）：`fire_armor / 10.0` |

---

## 5. Actor 全局状态向量（`float32 [96]`）

| 索引 | 内容 |
| :---: | :--- |
| `0..3` | 己方当前四项资源：`log1p(food/wood/gold/stone) / log1p(20000)` |
| `4..7` | 己方过去 `60s` 四项资源净收入速率归一化 |
| `8..12` | 当前人口 `pop/200`、人口上限 `pop_cap/200`、空闲农民 `min(idle,50)/50`、空闲军事 `min(idle_m,80)/80`、农民总数 `vils/120` |
| `13..16` | 当前时代 one-hot（黑暗/封建/城堡/帝王） |
| `17..20` | 己方各资源采集农民占比（粮/木/金/石） |
| `21..24` | 陆地兵力/海战兵力/攻城器/渔商船占比与规模 `log1p` |
| `25..28` | 市场挂单活跃度 / 圣物持有数(`/5`) / 占领圣地数(`/3`) / 盟友数(`/7`) |
| `29..32` | 对局时钟 `min(t, 2700s)/2700`、地图宽 `W/256`、地图高 `H/256`、水域占比 |
| `33..36` | 己方 TC 数(`/5`)、码头数(`/5`)、地标存活比例、已建石城门数(`/16`) |
| `37..44` | 8 阵营存活与同盟状态位（自身槽位编码） |
| `45..60` | **已解锁科技语义摘要（16 维）**：铁匠铺近/远攻防与攻城工程、伐木/采矿/磨坊、专业侦察兵、大学化学/生物/建筑学/弹道/沸油、码头船体/火药/渔业 |
| `61..68` | 上一步动作回执摘要（是否被掩码/超时延迟标记、上次 verb 归一化、当前主力阵型） |
| `69..74` | **【新增】三大胜利倒计时摘要**：己/敌圣地倒计时进度（2 维）、己/敌**世界奇观**存在与倒计时进度（4 维） |
| `75..79` | 预留扩展位（置 `0.0`，供赛季规则/特殊文明机制使用） |
| `80..95` | **`civ_trait_vector[16]`**：文明全局特性语义向量（v1.0 标准文明为固定特征；v1.1 非对称文明填入经济/军事/影响力/科技/防御/海战加成） |

---

## 6. 候选目录双线性打分协议（Option B — `AoaCivCatalog`）

- 建造 **`BUILD[32]`**（含木墙/石墙/奇观/战地冲车攻城塔）、训练 **`TRAIN[32]`**、科技/时代 **`TECH[64]`** 三个目录在**对局初始化时**由 `aoa_get_civ_catalog()` 一次性返回；
- 每个候选条目由 **`32` 维语义属性向量**描述（`float32`）：造价(4)、人口(1)、耗时(1)、最低时代 one-hot(4)、职能类别(4)、核心数值/光环摘要(8)、克制或加成标签(4)、特殊标志（需靠岸/需资源邻接/可登墙/地标或奇观/战地可建）(4)、`valid_slot` 与 `civ_unique_flag`(2)；
- 开局调用 `catalog_encoder.onnx` 缓存 `K_build [32,128]` / `K_train [32,128]` / `K_tech [64,128]`；每步点积 **`(q @ K^T) / sqrt(128)`** + Stage 1 掩码。v1.1 加非对称文明**零改 ONNX shape**。

---

## 7. 24 动作动词枚举与三段式条件掩码流程

### 7.1 动作动词（`AoaVerb`, `0..23`）

| ID | 动词名 | Stage 1 附带目录 | Stage 2 选择内容 | Stage 3 目标 / 精细参数 | 特殊交互说明 |
| :---: | :--- | :--- | :--- | :--- | :--- |
| `0` | `NO_OP` | — | 无 | 无 | 保持节奏 |
| `1` | `MOVE` | — | 选兵原语 | 目标 `coarse_xy + fine_4x4` | 陆/海/墙顶合法性由所选单位决定 |
| `2` | `ATTACK_MOVE` | — | 选兵原语 | 目标 `coarse_xy + fine_4x4` | 沿途交战 |
| `3` | `ATTACK_TARGET` | — | 选兵原语 | 目标 `EntityID` | 集火 / 火把拆建筑 |
| `4` | `GATHER_OR_INTERACT` | — | 选兵原语 | 目标 `EntityID` 或 `coarse_xy + fine_4x4` | **统一覆盖**：采资源、狩猎、牵羊、**专业侦察兵扛鹿**、**僧侣捡/放圣物**、陆海贸易 |
| `5` | `BUILD_STRUCTURE` | `build_slot (0..31)` | 合法 `coarse_xy` | `6×6×12` 补丁 → `fine_4x4` | 含建筑/码头/地标/**奇观**/步兵**战地造冲车与攻城塔** |
| `6` | `BUILD_WALL` | **`build_slot`（木墙/石墙）** | 起点 `coarse_xy` | `fine_4x4` + `dir_8` + `length_1..16` | **已修复**：明确区分木墙 vs 石墙并连续自动拼接 |
| `7` | `TRAIN_UNIT_X1` | `train_slot (0..31)` | 生产建筑 `EntityID` | 无 | 单次排 1 单位 |
| `8` | `TRAIN_UNIT_X5` | `train_slot (0..31)` | 生产建筑 `EntityID` | 无 | 等价 `Shift+快捷键` 批量排 5 |
| `9` | `RESEARCH_TECH` | `tech_slot (0..63)` | 对应建筑 `EntityID` | 无 | 含双选时代地标触发、沸油、专业侦察兵等 |
| `10` | `SET_RALLY_POINT` | — | 建筑/TC/码头 `EntityID` | 目标 `coarse_xy + fine_4x4` | 集结点 |
| `11` | `GARRISON_OR_BOARD` | — | 选兵原语 | 目标 `EntityID` | 驻防加箭 / 登运兵船（可外射） |
| `12` | `UNGARRISON_OR_UNLOAD` | — | 建筑/运兵船 `EntityID` | 目标 `coarse_xy + fine_4x4` | 撤出 / 跨海抢滩卸载 |
| `13` | `CLIMB_WALL` | — | 选兵原语（步/弓） | `EntityID`（城门/坡道/攻城塔）或墙顶 `xy` | 登墙或下墙 |
| `14` | `DOCK_SIEGE_TOWER` | — | 攻城塔 `EntityID` | 目标 `coarse_xy + fine_4x4` | 靠敌墙建立登墙通道 |
| `15` | `TOGGLE_GATE` | — | — | 目标 `EntityID`（己方石城门） | 开/关/锁定 |
| `16` | `REPAIR` | — | 农民选兵原语 | `EntityID` 或墙段 `xy` | 维修 |
| `17` | `STOP_OR_HOLD` | — | 选兵原语 | 无 | 停止 / 原地坚守（长矛兵触发架枪） |
| `18` | `ASSIGN_CONTROL_GROUP` | — | 选兵原语 | 编队槽 `0..9` | 共享 10 个编队 |
| `19` | `MARKET_EXCHANGE` | **`market_op (0..5)`** | 己方市场 `EntityID` | 无 | **【新增】**买/卖 粮/木/石 |
| `20` | `SET_FORMATION` | — | 选兵原语 | **`formation_idx (0..3)`** | **【新增】**线阵 / 散阵 / 方阵 / 楔形阵 |
| `21` | `CONVERT_WOLOLO` | — | 持圣物僧侣 `EntityID` | 无 | **【新增】**读条群体招降周围敌军 |
| `22` | `PACK_OR_UNPACK_SIEGE` | — | 攻城器 `EntityID` | 无 | **【新增】**切换架设/打包状态 |
| `23` | `USE_UNIT_ABILITY` | — | 选兵原语 | 目标 `EntityID` 或 `xy`（可选） | **【新增】**僧侣治疗及 v1.1 文明专属主动技 |

### 7.2 5 种固定深度选兵原语（`AoaSelectMode`，与 C 代码严格对齐）

- `0: AOA_SEL_NONE`（无选择源，如 `NO_OP` / `TOGGLE_GATE`）
- `1: AOA_SEL_SINGLE_ENTITY` → 指定 `entity_slot (0..447)`
- `2: AOA_SEL_TYPE_IN_AREA` → 指定 `entity_class (0..23)` + `coarse_xy (0..4095)` + `radius_idx (0..3)`
- `3: AOA_SEL_CONTROL_GROUP` → 指定 `group_idx (0..9)`
- `4: AOA_SEL_IDLE_VILLAGER` → 一键选中空闲农民
- `5: AOA_SEL_ALL_IDLE_MILITARY` → 一键选中空闲军事单位

---

## 8. 特权 Critic 观测与显存总账（仅训练期激活）

| 结构 | 形状 / 大小 | 说明 |
| :--- | :--- | :--- |
| `spatial_unmasked` | `uint8 [24][64][64]`（`96 KiB`） | 无迷雾全图真实状态（含隐身林内单位真实位置与敌我经济/军力/威胁） |
| `players_global` | `float32 [8][32]`（`1 KiB`） | 全部 8 槽真实资源、收入、人口、军力、时代、科技、TC/码头、奇观进度 |
| `aux_targets` | `float32 [32]`（`128 B`） | AlphaStar 辅助表征头监督目标 |

**单帧 Rollout Buffer 实算（`~333 KiB/帧`）**：
- Actor：`192 KiB`（`48×64×64`）+ `38.5 KiB`（`448×44` fp16）+ `~4.5 KiB`（全局/补丁/掩码）= **`235 KiB/帧`**
- Privileged Critic：`96 KiB` + `~2 KiB` = **`98 KiB/帧`**
- **RTX 4060 笔记本（16GB RAM 默认）**：`32 envs × 128 = 4,096 帧/轮` → **`~1.30 GiB` RAM**（`microbatch=16` `bf16` 显存 `~4.5–6.0 GB`）
- **Colab L4（24GB VRAM）**：`64 envs × 128 = 8,192 帧/轮` → **`~2.60 GiB` RAM**

---

## 9. C99 头文件接口（`core/capi/aoa_capi_v1.h` — FROZEN v1.0）

```c
#ifndef AOA_CAPI_V1_H
#define AOA_CAPI_V1_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AOA_CAPI_VERSION_MAJOR  1u
#define AOA_CAPI_VERSION_MINOR  0u
#define AOA_TICK_HZ             16u
#define AOA_AI_STEP_TICKS       8u
#define AOA_AI_CMD_DELAY_TICKS  4u
#define AOA_MAX_PLAYERS         8u
#define AOA_MAX_MAP_DIM         256u
#define AOA_SPATIAL_GRID_DIM    64u
#define AOA_SUBTILE_DIM         4u
#define AOA_FINE_PATCH_DIM      6u
#define AOA_ACTOR_SPATIAL_CH    48u
#define AOA_FINE_PATCH_CH       12u
#define AOA_MAX_ENTITIES        448u
#define AOA_ENTITY_FEAT_DIM     44u
#define AOA_GLOBAL_FEAT_DIM     96u
#define AOA_PRIV_SPATIAL_CH     24u
#define AOA_PRIV_GLOBAL_DIM     32u
#define AOA_AUX_TARGET_DIM      32u
#define AOA_CATALOG_ATTR_DIM    32u
#define AOA_MAX_BUILD_SLOTS     32u
#define AOA_MAX_TRAIN_SLOTS     32u
#define AOA_MAX_TECH_SLOTS      64u
#define AOA_NUM_VERBS           24u
#define AOA_NUM_FORMATIONS      4u
#define AOA_MARKET_OPS          6u
#define AOA_NUM_ENTITY_CLASSES  24u
#define AOA_NUM_AREA_RADII      4u
#define AOA_NUM_CONTROL_GROUPS  10u
#define AOA_WALL_DIRS           8u
#define AOA_WALL_MAX_LEN        16u

typedef struct AoaWorld  AoaWorld;
typedef struct AoaReplay AoaReplay;

typedef enum AoaStatus {
    AOA_OK = 0,
    AOA_ERR_INVALID_ARG = -1,
    AOA_ERR_INVALID_TICK = -2,
    AOA_ERR_OUT_OF_RANGE = -3,
    AOA_ERR_ILLEGAL_ACTION = -4,
    AOA_ERR_BUFFER_TOO_SMALL = -5,
    AOA_ERR_IO = -6
} AoaStatus;

typedef enum AoaSelectMode {
    AOA_SEL_NONE = 0,
    AOA_SEL_SINGLE_ENTITY = 1,
    AOA_SEL_TYPE_IN_AREA = 2,
    AOA_SEL_CONTROL_GROUP = 3,
    AOA_SEL_IDLE_VILLAGER = 4,
    AOA_SEL_ALL_IDLE_MILITARY = 5
} AoaSelectMode;

typedef enum AoaFormation {
    AOA_FORM_LINE = 0,
    AOA_FORM_SPREAD = 1,
    AOA_FORM_BOX = 2,
    AOA_FORM_WEDGE = 3
} AoaFormation;

typedef enum AoaVerb {
    AOA_VERB_NO_OP = 0,
    AOA_VERB_MOVE = 1,
    AOA_VERB_ATTACK_MOVE = 2,
    AOA_VERB_ATTACK_TARGET = 3,
    AOA_VERB_GATHER_OR_INTERACT = 4,
    AOA_VERB_BUILD_STRUCTURE = 5,
    AOA_VERB_BUILD_WALL = 6,
    AOA_VERB_TRAIN_UNIT_X1 = 7,
    AOA_VERB_TRAIN_UNIT_X5 = 8,
    AOA_VERB_RESEARCH_TECH = 9,
    AOA_VERB_SET_RALLY_POINT = 10,
    AOA_VERB_GARRISON_OR_BOARD = 11,
    AOA_VERB_UNGARRISON_OR_UNLOAD = 12,
    AOA_VERB_CLIMB_WALL = 13,
    AOA_VERB_DOCK_SIEGE_TOWER = 14,
    AOA_VERB_TOGGLE_GATE = 15,
    AOA_VERB_REPAIR = 16,
    AOA_VERB_STOP_OR_HOLD = 17,
    AOA_VERB_ASSIGN_CONTROL_GROUP = 18,
    AOA_VERB_MARKET_EXCHANGE = 19,
    AOA_VERB_SET_FORMATION = 20,
    AOA_VERB_CONVERT_WOLOLO = 21,
    AOA_VERB_PACK_OR_UNPACK_SIEGE = 22,
    AOA_VERB_USE_UNIT_ABILITY = 23
} AoaVerb;

typedef struct AoaCivCatalog {
    float build_attrs[AOA_MAX_BUILD_SLOTS][AOA_CATALOG_ATTR_DIM];
    float train_attrs[AOA_MAX_TRAIN_SLOTS][AOA_CATALOG_ATTR_DIM];
    float tech_attrs[AOA_MAX_TECH_SLOTS][AOA_CATALOG_ATTR_DIM];
    float civ_trait_vector[16];
    uint8_t build_count;
    uint8_t train_count;
    uint8_t tech_count;
    uint8_t reserved;
} AoaCivCatalog;

typedef struct AoaActorObs {
    uint32_t tick;
    uint8_t  player_slot;
    uint8_t  map_w_coarse;   /* W / 4, <= 64 (26/32/40/48/64) */
    uint8_t  map_h_coarse;   /* H / 4, <= 64 */
    uint8_t  reserved;
    uint8_t  spatial[AOA_ACTOR_SPATIAL_CH][AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM];
    uint16_t entities_fp16[AOA_MAX_ENTITIES][AOA_ENTITY_FEAT_DIM];
    uint32_t entity_ids[AOA_MAX_ENTITIES]; /* 0 for padding */
    float    global_state[AOA_GLOBAL_FEAT_DIM];
} AoaActorObs;

typedef struct AoaFinePatch {
    uint8_t coarse_x;
    uint8_t coarse_y;
    uint8_t reserved[2];
    uint8_t data[AOA_FINE_PATCH_CH][AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM];
} AoaFinePatch;

typedef struct AoaPrivilegedObs {
    uint32_t tick;
    uint8_t  spatial_unmasked[AOA_PRIV_SPATIAL_CH][AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM];
    float    players_global[AOA_MAX_PLAYERS][AOA_PRIV_GLOBAL_DIM];
    float    aux_targets[AOA_AUX_TARGET_DIM];
    uint8_t  player_alive[AOA_MAX_PLAYERS];
    uint8_t  player_team[AOA_MAX_PLAYERS];
} AoaPrivilegedObs;

/* Three-stage conditional masks (bitsets packed LSB-first, 1 = legal) */
typedef struct AoaMaskStage1 {
    uint32_t verb_mask;         /* bits 0..23 */
    uint32_t build_slot_mask;   /* bits 0..31 (incl. wood/stone wall & Wonder) */
    uint32_t train_slot_mask;   /* bits 0..31 */
    uint64_t tech_slot_mask;    /* bits 0..63 */
    uint8_t  market_op_mask;    /* bits 0..5: buy/sell food/wood/stone */
    uint8_t  reserved[7];
} AoaMaskStage1;

typedef struct AoaStage1Choice {
    uint8_t verb;               /* AoaVerb 0..23 */
    uint8_t catalog_slot;       /* build/train/tech/market_op index, or 0 */
    uint8_t reserved[2];
} AoaStage1Choice;

typedef struct AoaMaskStage2 {
    uint8_t  select_mode_mask;     /* bits 0..5 */
    uint8_t  entity_class_mask[3]; /* 24 bits */
    uint16_t control_group_mask;   /* 10 bits */
    uint16_t area_radius_mask;     /* 4 bits */
    uint8_t  entity_slot_mask[AOA_MAX_ENTITIES / 8];      /* 56 bytes */
    uint8_t  coarse_xy_mask[(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM) / 8]; /* 512 bytes */
} AoaMaskStage2;

typedef struct AoaStage2Choice {
    uint8_t  select_mode;
    uint8_t  entity_class;
    uint8_t  area_radius_idx;
    uint8_t  control_group_idx;
    uint16_t src_entity_slot;
    uint16_t coarse_xy;         /* cy * 64 + cx */
} AoaStage2Choice;

typedef struct AoaMaskStage3 {
    uint16_t fine_4x4_mask;     /* 16 bits: fy * 4 + fx */
    uint8_t  wall_dir_mask;     /* 8 bits */
    uint8_t  formation_mask;    /* 4 bits: AoaFormation 0..3 */
    uint16_t wall_len_mask[AOA_WALL_DIRS]; /* per dir: bits 0..15 => len 1..16 */
    uint16_t control_group_dst_mask;       /* 10 bits */
    uint8_t  target_entity_slot_mask[AOA_MAX_ENTITIES / 8]; /* 56 bytes */
    uint8_t  target_coarse_xy_mask[(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM) / 8]; /* 512 bytes */
} AoaMaskStage3;

typedef struct AoaAiAction {
    uint32_t exec_tick;         /* must be sample_tick + AOA_AI_CMD_DELAY_TICKS */
    uint8_t  player_slot;
    uint8_t  verb;
    uint8_t  catalog_slot;
    uint8_t  select_mode;
    uint8_t  entity_class;
    uint8_t  area_radius_idx;
    uint8_t  control_group_idx;
    uint8_t  fine_4x4_idx;
    uint8_t  wall_dir;
    uint8_t  wall_len;          /* 1..16 */
    uint8_t  formation_idx;     /* AoaFormation 0..3 */
    uint8_t  reserved;
    uint16_t src_entity_slot;
    uint16_t dst_entity_slot;
    uint16_t src_coarse_xy;
    uint16_t dst_coarse_xy;
} AoaAiAction;

/* Unified Human / Future Lockstep Command */
typedef struct AoaHumanCommand {
    uint32_t exec_tick;
    uint8_t  player_slot;
    uint8_t  verb;              /* AoaVerb 0..23 */
    uint8_t  catalog_slot;
    uint8_t  param_u8;          /* formation_idx / wall_dir / control_group_idx */
    uint8_t  wall_len;
    uint8_t  reserved[3];
    uint32_t target_entity_id;  /* 0 if spatial */
    uint16_t target_tile_x;     /* 0..255 */
    uint16_t target_tile_y;     /* 0..255 */
    uint32_t selected_count;
    const uint32_t* selected_entity_ids;
} AoaHumanCommand;

/* Lifecycle & Determinism */
AoaWorld* aoa_create(uint64_t seed, const char* ruleset_json, uint32_t player_count,
                     uint16_t map_w, uint16_t map_h);
void      aoa_destroy(AoaWorld* w);
AoaStatus aoa_step_tick(AoaWorld* w);
uint32_t  aoa_get_tick(const AoaWorld* w);
uint64_t  aoa_state_hash(const AoaWorld* w); /* XXH64 over deterministic state */

/* Catalog & Observations */
AoaStatus aoa_get_civ_catalog(const AoaWorld* w, uint8_t player_slot, AoaCivCatalog* out);
AoaStatus aoa_get_actor_obs(const AoaWorld* w, uint8_t player_slot, AoaActorObs* out);
AoaStatus aoa_extract_fine_patch(const AoaWorld* w, uint8_t player_slot,
                                 uint8_t coarse_x, uint8_t coarse_y,
                                 const AoaStage1Choice* s1, AoaFinePatch* out);
#ifndef AOA_NO_PRIVILEGED
AoaStatus aoa_get_privileged_obs(const AoaWorld* w, AoaPrivilegedObs* out);
#endif

/* Three-Stage Conditional Masks & Action Submission */
AoaStatus aoa_mask_stage1(const AoaWorld* w, uint8_t player_slot, AoaMaskStage1* out);
AoaStatus aoa_mask_stage2(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, AoaMaskStage2* out);
AoaStatus aoa_mask_stage3(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, const AoaStage2Choice* s2,
                          AoaMaskStage3* out);
AoaStatus aoa_submit_ai_action(AoaWorld* w, const AoaAiAction* act);
AoaStatus aoa_submit_human_command(AoaWorld* w, const AoaHumanCommand* cmd);

/* .aoarep Deterministic Replay Recording & Streaming Playback */
AoaStatus  aoa_replay_start_record(AoaWorld* w);
AoaStatus  aoa_replay_stop_and_save(AoaWorld* w, const char* path);
AoaReplay* aoa_replay_open(const char* path);
AoaStatus  aoa_replay_step_next(AoaReplay* r, AoaWorld* w, uint8_t* out_eof);
void       aoa_replay_close(AoaReplay* r);

/* Unified Lockstep check: player_slot AI decision permitted iff (tick % 8 == player_slot) */
int aoa_is_ai_decision_tick(uint32_t tick, uint8_t player_slot);

#ifdef __cplusplus
}
#endif
#endif /* AOA_CAPI_V1_H */
```

---

## 10. 已冻结确认项（FROZEN v1.0 Sign-Off Checklist）

1. [x] **五档地图尺寸**：`104×104`（1v1 默认）/ `128×128` / `160×160` / `192×192` / `256×256`（Gigantic 上限）已确认锁定。
2. [x] **Actor `48` 通道 + 局部补丁 `12×6×6`**：含隐身森林、深/浅鱼与鹿尸、影响力光环、沸油/招降 AoE 威胁已确认完整。
3. [x] **静态 `448 × 44` 实体槽**：新增冲锋/架枪眩晕、攻城架设/打包、阵型、火焰护甲及隐身/扛鹿标志已确认锁定。
4. [x] **`24` 动词 + 人类指令与录像接口**：市场买卖、木/石墙区分、4 阵型、持圣物招降、攻城架设、通用主动技以及 `aoa_submit_human_command` / `.aoarep` API 已确认齐全。
5. [x] **模型规模与错峰**：`20M–25M` Actor（`~35M` 总训练，`4060` 默认 `32×128` / `L4` `64×128`）+ `tick % 8 == player_slot` + `K = 4 ticks (250ms)` 已确认锁定。

> 本规范已正式冻结为 **FROZEN v1.0** 并落地于 [`core/capi/aoa_capi_v1.h`](../core/capi/aoa_capi_v1.h)，供 **M0–M6+** 全阶段（跨平台 CMake + `Fixed32`/`XXH64` 确定性核、Godot 4 客户端、ONNX 推理与训练管线）直接遵循，不再变更破坏性 ABI 契约。
