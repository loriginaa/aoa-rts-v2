#ifndef AOA_REPLAY_REPLAY_FORMAT_HPP
#define AOA_REPLAY_REPLAY_FORMAT_HPP

#include "capi/aoa_capi_v1.h"
#include "math/xxh64.hpp"
#include "sim/command_queue.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aoa {
namespace replay {

static constexpr char kReplayMagic[8] = {'A', 'O', 'A', 'R', 'E', 'P', '0', '1'};
static constexpr uint16_t kReplayVersionMajor = 1u;
static constexpr uint16_t kReplayVersionMinor = 0u;
static constexpr size_t kReplayHeaderBytes = 72u;
static constexpr uint32_t kReplayFlagHasCheckpoints = 1u << 0;
static constexpr uint32_t kReplayCheckpointInterval = 160u;
static constexpr uint8_t kReplayCmdFlagIsAi = 1u << 0;

struct ReplayHeader {
    std::array<uint8_t, 8> magic{};
    uint16_t version_major = kReplayVersionMajor;
    uint16_t version_minor = kReplayVersionMinor;
    uint32_t flags = kReplayFlagHasCheckpoints;
    uint64_t seed = 0ULL;
    uint32_t player_count = 0u;
    uint16_t map_w = 0u;
    uint16_t map_h = 0u;
    uint16_t tick_hz = AOA_TICK_HZ;
    uint16_t reserved = 0u;
    uint32_t total_ticks = 0u;
    uint32_t command_count = 0u;
    uint32_t checkpoint_count = 0u;
    uint64_t ruleset_hash = 0ULL;
    uint64_t final_state_hash = 0ULL;
    uint64_t header_xxh64 = 0ULL;
};

struct ReplayCheckpoint {
    uint32_t tick = 0u;
    uint64_t state_hash = 0ULL;
};

namespace detail {

inline void write_u8(std::vector<uint8_t>& out, uint8_t v) {
    out.push_back(v);
}

inline void write_u16_le(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

inline void write_u32_le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline void write_u64_le(std::vector<uint8_t>& out, uint64_t v) {
    for (size_t i = 0u; i < 8u; ++i) {
        out.push_back(static_cast<uint8_t>((v >> (i * 8u)) & 0xFFu));
    }
}

inline void put_u16_le(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void put_u32_le(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void put_u64_le(uint8_t* dst, uint64_t v) noexcept {
    for (size_t i = 0u; i < 8u; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xFFu);
    }
}

inline bool read_u8(const uint8_t* data, size_t size, size_t& offset, uint8_t& out) noexcept {
    if (offset >= size || size - offset < 1u) {
        return false;
    }
    out = data[offset];
    offset += 1u;
    return true;
}

inline bool read_u16_le(const uint8_t* data, size_t size, size_t& offset, uint16_t& out) noexcept {
    if (offset > size || size - offset < 2u) {
        return false;
    }
    out = static_cast<uint16_t>(static_cast<uint16_t>(data[offset]) |
                                (static_cast<uint16_t>(data[offset + 1u]) << 8));
    offset += 2u;
    return true;
}

inline bool read_u32_le(const uint8_t* data, size_t size, size_t& offset, uint32_t& out) noexcept {
    if (offset > size || size - offset < 4u) {
        return false;
    }
    out = static_cast<uint32_t>(data[offset]) |
          (static_cast<uint32_t>(data[offset + 1u]) << 8) |
          (static_cast<uint32_t>(data[offset + 2u]) << 16) |
          (static_cast<uint32_t>(data[offset + 3u]) << 24);
    offset += 4u;
    return true;
}

inline bool read_u64_le(const uint8_t* data, size_t size, size_t& offset, uint64_t& out) noexcept {
    if (offset > size || size - offset < 8u) {
        return false;
    }
    uint64_t v = 0ULL;
    for (size_t i = 0u; i < 8u; ++i) {
        v |= (static_cast<uint64_t>(data[offset + i]) << (i * 8u));
    }
    out = v;
    offset += 8u;
    return true;
}

} // namespace detail

inline void encode_header(ReplayHeader& hdr, uint8_t out[kReplayHeaderBytes]) noexcept {
    for (size_t i = 0u; i < 8u; ++i) {
        hdr.magic[i] = static_cast<uint8_t>(kReplayMagic[i]);
        out[i] = hdr.magic[i];
    }
    detail::put_u16_le(out + 8u, hdr.version_major);
    detail::put_u16_le(out + 10u, hdr.version_minor);
    detail::put_u32_le(out + 12u, hdr.flags);
    detail::put_u64_le(out + 16u, hdr.seed);
    detail::put_u32_le(out + 24u, hdr.player_count);
    detail::put_u16_le(out + 28u, hdr.map_w);
    detail::put_u16_le(out + 30u, hdr.map_h);
    detail::put_u16_le(out + 32u, hdr.tick_hz);
    detail::put_u16_le(out + 34u, hdr.reserved);
    detail::put_u32_le(out + 36u, hdr.total_ticks);
    detail::put_u32_le(out + 40u, hdr.command_count);
    detail::put_u32_le(out + 44u, hdr.checkpoint_count);
    detail::put_u64_le(out + 48u, hdr.ruleset_hash);
    detail::put_u64_le(out + 56u, hdr.final_state_hash);
    hdr.header_xxh64 = aoa::math::xxh64(out, 64u, 0ULL);
    detail::put_u64_le(out + 64u, hdr.header_xxh64);
}

inline bool decode_header(const uint8_t* data, size_t size, ReplayHeader& out) noexcept {
    if (data == nullptr || size < kReplayHeaderBytes) {
        return false;
    }
    for (size_t i = 0u; i < 8u; ++i) {
        if (data[i] != static_cast<uint8_t>(kReplayMagic[i])) {
            return false;
        }
        out.magic[i] = data[i];
    }
    size_t off = 8u;
    if (!detail::read_u16_le(data, size, off, out.version_major) ||
        !detail::read_u16_le(data, size, off, out.version_minor) ||
        !detail::read_u32_le(data, size, off, out.flags) ||
        !detail::read_u64_le(data, size, off, out.seed) ||
        !detail::read_u32_le(data, size, off, out.player_count) ||
        !detail::read_u16_le(data, size, off, out.map_w) ||
        !detail::read_u16_le(data, size, off, out.map_h) ||
        !detail::read_u16_le(data, size, off, out.tick_hz) ||
        !detail::read_u16_le(data, size, off, out.reserved) ||
        !detail::read_u32_le(data, size, off, out.total_ticks) ||
        !detail::read_u32_le(data, size, off, out.command_count) ||
        !detail::read_u32_le(data, size, off, out.checkpoint_count) ||
        !detail::read_u64_le(data, size, off, out.ruleset_hash) ||
        !detail::read_u64_le(data, size, off, out.final_state_hash) ||
        !detail::read_u64_le(data, size, off, out.header_xxh64)) {
        return false;
    }
    if (off != kReplayHeaderBytes) {
        return false;
    }
    const uint64_t expected_hash = aoa::math::xxh64(data, 64u, 0ULL);
    if (out.header_xxh64 != expected_hash) {
        return false;
    }
    return true;
}

inline void encode_command(std::vector<uint8_t>& out, const aoa::sim::SimCommand& cmd) {
    detail::write_u32_le(out, cmd.exec_tick);
    detail::write_u8(out, cmd.player_slot);
    detail::write_u8(out, static_cast<uint8_t>(cmd.verb));
    detail::write_u8(out, cmd.catalog_slot);
    detail::write_u8(out, cmd.param_u8);
    detail::write_u8(out, cmd.wall_len);
    detail::write_u8(out, cmd.is_ai ? kReplayCmdFlagIsAi : 0u);
    detail::write_u8(out, static_cast<uint8_t>(cmd.select_mode));
    detail::write_u8(out, cmd.entity_class);
    detail::write_u8(out, cmd.area_radius_idx);
    detail::write_u8(out, cmd.control_group_idx);
    detail::write_u16_le(out, cmd.src_coarse_xy);
    detail::write_u16_le(out, cmd.target_tile_x);
    detail::write_u16_le(out, cmd.target_tile_y);
    detail::write_u32_le(out, cmd.target_entity_id);
    detail::write_u32_le(out, static_cast<uint32_t>(cmd.selected_entity_ids.size()));
    for (uint32_t id : cmd.selected_entity_ids) {
        detail::write_u32_le(out, id);
    }
}

inline bool decode_command(const uint8_t* data,
                           size_t size,
                           size_t& offset,
                           aoa::sim::SimCommand& out) {
    uint8_t verb_u8 = 0u;
    uint8_t cmd_flags = 0u;
    uint8_t sel_mode_u8 = 0u;
    uint32_t sel_count = 0u;

    if (!detail::read_u32_le(data, size, offset, out.exec_tick) ||
        !detail::read_u8(data, size, offset, out.player_slot) ||
        !detail::read_u8(data, size, offset, verb_u8) ||
        !detail::read_u8(data, size, offset, out.catalog_slot) ||
        !detail::read_u8(data, size, offset, out.param_u8) ||
        !detail::read_u8(data, size, offset, out.wall_len) ||
        !detail::read_u8(data, size, offset, cmd_flags) ||
        !detail::read_u8(data, size, offset, sel_mode_u8) ||
        !detail::read_u8(data, size, offset, out.entity_class) ||
        !detail::read_u8(data, size, offset, out.area_radius_idx) ||
        !detail::read_u8(data, size, offset, out.control_group_idx) ||
        !detail::read_u16_le(data, size, offset, out.src_coarse_xy) ||
        !detail::read_u16_le(data, size, offset, out.target_tile_x) ||
        !detail::read_u16_le(data, size, offset, out.target_tile_y) ||
        !detail::read_u32_le(data, size, offset, out.target_entity_id) ||
        !detail::read_u32_le(data, size, offset, sel_count)) {
        return false;
    }

    if (verb_u8 >= AOA_NUM_VERBS || sel_mode_u8 > AOA_SEL_ALL_IDLE_MILITARY) {
        return false;
    }
    const size_t remaining = size - offset;
    if (static_cast<size_t>(sel_count) > remaining / 4u) {
        return false;
    }

    out.seq_id = 0u;
    out.is_ai = (cmd_flags & kReplayCmdFlagIsAi) != 0u;
    out.verb = static_cast<AoaVerb>(verb_u8);
    out.select_mode = static_cast<AoaSelectMode>(sel_mode_u8);
    out.selected_entity_ids.clear();
    out.selected_entity_ids.reserve(sel_count);
    for (uint32_t i = 0u; i < sel_count; ++i) {
        uint32_t eid = 0u;
        if (!detail::read_u32_le(data, size, offset, eid)) {
            return false;
        }
        out.selected_entity_ids.push_back(eid);
    }
    return true;
}

} // namespace replay
} // namespace aoa

#endif // AOA_REPLAY_REPLAY_FORMAT_HPP
