#include "fixed32.hpp"
#include "isqrt64.hpp"
#include "rng.hpp"
#include "trig_lut.hpp"
#include "xxh64.hpp"
#include "capi/aoa_capi_v1.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

using aoa::math::Fixed32;
using aoa::math::XXH64State;
using aoa::math::XorShift64Star;

inline void feed_u16(XXH64State& h, uint16_t v) noexcept {
    const uint8_t buf[2] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu)
    };
    h.update(buf, sizeof(buf));
}

inline void feed_u32(XXH64State& h, uint32_t v) noexcept {
    const uint8_t buf[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    h.update(buf, sizeof(buf));
}

inline void feed_i32(XXH64State& h, int32_t v) noexcept {
    feed_u32(h, static_cast<uint32_t>(v));
}

inline void feed_u64(XXH64State& h, uint64_t v) noexcept {
    const uint8_t buf[8] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu),
        static_cast<uint8_t>((v >> 32) & 0xFFu),
        static_cast<uint8_t>((v >> 40) & 0xFFu),
        static_cast<uint8_t>((v >> 48) & 0xFFu),
        static_cast<uint8_t>((v >> 56) & 0xFFu)
    };
    h.update(buf, sizeof(buf));
}

uint64_t run_determinism_workload() noexcept {
    XXH64State hasher(0ULL);

    // 1. Fixed32 arithmetic & saturation workload
    static constexpr int32_t kFixedInputs[] = {
        0, 1, -1, 32768, -32768, 65536, -65536, 102944, -102944,
        205887, -205887, 411775, 12345678, -12345678,
        INT32_MAX, INT32_MIN, INT32_MAX - 1, INT32_MIN + 1
    };
    for (int32_t ra : kFixedInputs) {
        const Fixed32 a = Fixed32::from_raw(ra);
        feed_i32(hasher, a.trunc_int());
        feed_i32(hasher, a.floor_int());
        feed_i32(hasher, a.round_int());
        feed_i32(hasher, (-a).raw());
        feed_i32(hasher, a.abs().raw());

        for (int32_t rb : kFixedInputs) {
            const Fixed32 b = Fixed32::from_raw(rb);
            feed_i32(hasher, (a + b).raw());
            feed_i32(hasher, (a - b).raw());
            feed_i32(hasher, (a * b).raw());
            feed_i32(hasher, (a / b).raw());
            feed_i32(hasher, aoa::math::mul_acc(a, b, Fixed32::half()).raw());
        }
    }

    for (int32_t num = -10; num <= 10; ++num) {
        for (int32_t den = -5; den <= 5; ++den) {
            feed_i32(hasher, Fixed32::from_ratio(num, den).raw());
        }
    }

    // 2. isqrt64 & sqrt_fx workload
    static constexpr uint64_t kSqrtInputs[] = {
        0ULL, 1ULL, 2ULL, 3ULL, 4ULL, 5ULL, 7ULL, 15ULL, 16ULL, 17ULL,
        255ULL, 256ULL, 257ULL, 65535ULL, 65536ULL, 65537ULL,
        1000000007ULL, 4294967295ULL, 4294967296ULL,
        0x123456789ABCDEF0ULL, 0x7FFFFFFFFFFFFFFFULL,
        UINT64_MAX - 1ULL, UINT64_MAX
    };
    for (uint64_t v : kSqrtInputs) {
        feed_u32(hasher, aoa::math::isqrt64(v));
    }
    for (uint32_t shift = 0u; shift < 64u; ++shift) {
        const uint64_t p2 = 1ULL << shift;
        feed_u32(hasher, aoa::math::isqrt64(p2 - 1ULL));
        feed_u32(hasher, aoa::math::isqrt64(p2));
        feed_u32(hasher, aoa::math::isqrt64(p2 | 0x55ULL));
    }
    for (int32_t ra : kFixedInputs) {
        feed_i32(hasher, aoa::math::sqrt_fx(Fixed32::from_raw(ra)).raw());
    }

    // 3. Trig LUT across all 65536 brad angles & sample grid
    for (uint32_t angle = 0u; angle < 65536u; ++angle) {
        const uint16_t b = static_cast<uint16_t>(angle);
        feed_i32(hasher, aoa::math::sin_brad(b).raw());
        feed_i32(hasher, aoa::math::cos_brad(b).raw());
        if ((angle & 255u) == 0u) {
            feed_i32(hasher, aoa::math::brad_to_rad(b).raw());
        }
    }

    static constexpr int32_t kCoords[] = {
        0, 1, -1, 2, -2, 17, -17, 255, -255, 256, -256,
        65536, -65536, 1000000, -1000000, INT32_MAX, INT32_MIN
    };
    for (int32_t y : kCoords) {
        for (int32_t x : kCoords) {
            feed_u16(hasher, aoa::math::atan2_brad(y, x));
            feed_i32(hasher, aoa::math::atan2_fx(Fixed32::from_raw(y), Fixed32::from_raw(x)).raw());
        }
    }

    for (int32_t i = -32; i <= 32; ++i) {
        const Fixed32 rad = Fixed32::from_ratio(i * 205887LL, 16LL * 65536LL);
        feed_u16(hasher, aoa::math::rad_to_brad(rad));
        feed_i32(hasher, aoa::math::sin_fx(rad).raw());
        feed_i32(hasher, aoa::math::cos_fx(rad).raw());
    }

    // 4. XorShift64Star across 1000 draws from fixed seeds (0 and 0xDEADBEEFCAFEBABEULL)
    static constexpr uint64_t kRngSeeds[] = {0ULL, 0xDEADBEEFCAFEBABEULL};
    for (uint64_t s : kRngSeeds) {
        XorShift64Star rng(s);
        feed_u64(hasher, rng.state());
        for (uint32_t i = 0u; i < 1000u; ++i) {
            feed_u64(hasher, rng.next_u64());
            feed_u32(hasher, rng.range_u32((i % 97u) + 1u));
            feed_i32(hasher, rng.range_fx(Fixed32::from_int(-50), Fixed32::from_int(50)).raw());
        }
    }

    // 5. AoaWorld C ABI stub lifecycle
    AoaWorld* world = aoa_create(0x13579BDF2468ACE0ULL, nullptr, 4u, 128u, 128u);
    if (world != nullptr) {
        feed_u64(hasher, aoa_state_hash(world));
        for (uint32_t t = 0u; t < 24u; ++t) {
            for (uint8_t p = 0u; p < 8u; ++p) {
                feed_i32(hasher, aoa_is_ai_decision_tick(aoa_get_tick(world), p));
            }
            const AoaStatus st = aoa_step_tick(world);
            feed_i32(hasher, static_cast<int32_t>(st));
            feed_u32(hasher, aoa_get_tick(world));
            feed_u64(hasher, aoa_state_hash(world));
        }
        aoa_destroy(world);
    } else {
        feed_u32(hasher, 0xDEAD0001u);
    }

    return hasher.digest();
}

void format_hex_lower(uint64_t value, char out[17]) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        const unsigned int shift = static_cast<unsigned int>((15 - i) * 4);
        out[i] = kHex[(value >> shift) & 0xFULL];
    }
    out[16] = '\0';
}

} // namespace

int main(int argc, char** argv) {
    const char* expected_hex = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--expected") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Error: --expected requires a 16-hex argument\n");
                return 1;
            }
            expected_hex = argv[++i];
        } else {
            std::fprintf(stderr, "Error: unknown argument '%s'\n", argv[i]);
            return 1;
        }
    }

    const uint64_t digest = run_determinism_workload();
    char actual_hex[17];
    format_hex_lower(digest, actual_hex);

    std::printf("XXH64=%s\n", actual_hex);

    if (expected_hex != nullptr) {
        if (std::strcmp(actual_hex, expected_hex) != 0) {
            std::fprintf(stderr, "Determinism mismatch: expected %s, got %s\n",
                         expected_hex, actual_hex);
            return 1;
        }
    }

    return 0;
}
