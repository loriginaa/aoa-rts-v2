#include "math/fixed32.hpp"
#include "math/isqrt64.hpp"
#include "math/rng.hpp"
#include "math/trig_lut.hpp"
#include "math/xxh64.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::math::XXH64State;
using aoa::math::XorShift64Star;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

void test_fixed32() {
    // Constants
    EXPECT(Fixed32::zero().raw() == 0);
    EXPECT(Fixed32::one().raw() == 65536);
    EXPECT(Fixed32::half().raw() == 32768);
    EXPECT(Fixed32::pi().raw() == 205887);
    EXPECT(Fixed32::two_pi().raw() == 411775);
    EXPECT(Fixed32::half_pi().raw() == 102944);
    EXPECT(Fixed32::min_val().raw() == INT32_MIN);
    EXPECT(Fixed32::max_val().raw() == INT32_MAX);

    // from_int & clamping
    EXPECT(Fixed32::from_int(0) == Fixed32::zero());
    EXPECT(Fixed32::from_int(1) == Fixed32::one());
    EXPECT(Fixed32::from_int(-5).raw() == -5 * 65536);
    EXPECT(Fixed32::from_int(40000) == Fixed32::max_val());
    EXPECT(Fixed32::from_int(-40000) == Fixed32::min_val());

    // from_ratio table
    struct RatioCase {
        int64_t num;
        int64_t den;
        int32_t expected_raw;
    };
    static constexpr RatioCase kRatios[] = {
        {1, 0, 0},
        {0, 5, 0},
        {1, 2, 32768},
        {-1, 2, -32768},
        {1, -4, -16384},
        {-3, -4, 49152},
        {100000, 1, INT32_MAX},
        {-100000, 1, INT32_MIN},
        {1000000000000LL, 2000000000000LL, 32768},
    };
    for (const auto& c : kRatios) {
        EXPECT(Fixed32::from_ratio(c.num, c.den).raw() == c.expected_raw);
    }

    // trunc_int / floor_int / round_int including negative fractions & INT32_MIN
    struct ConvCase {
        int32_t raw;
        int32_t trunc_v;
        int32_t floor_v;
        int32_t round_v;
    };
    static constexpr ConvCase kConvs[] = {
        {0, 0, 0, 0},
        {16384, 0, 0, 0},      // +0.25
        {32768, 0, 0, 1},      // +0.50
        {49152, 0, 0, 1},      // +0.75
        {65536, 1, 1, 1},      // +1.00
        {-16384, 0, -1, 0},    // -0.25
        {-32768, 0, -1, -1},   // -0.50
        {-49152, 0, -1, -1},   // -0.75
        {-65536, -1, -1, -1},  // -1.00
        {-98304, -1, -2, -2},  // -1.50
        {INT32_MIN, -32768, -32768, -32768},
        {INT32_MAX, 32767, 32768 - 1, 32768},
    };
    for (const auto& c : kConvs) {
        const Fixed32 f = Fixed32::from_raw(c.raw);
        EXPECT(f.trunc_int() == c.trunc_v);
        EXPECT(f.floor_int() == c.floor_v);
        EXPECT(f.round_int() == c.round_v);
    }

    // Saturation & unary minus on INT32_MIN
    EXPECT((-Fixed32::min_val()) == Fixed32::max_val());
    EXPECT(Fixed32::min_val().abs() == Fixed32::max_val());
    EXPECT((Fixed32::max_val() + Fixed32::one()) == Fixed32::max_val());
    EXPECT((Fixed32::min_val() - Fixed32::one()) == Fixed32::min_val());
    EXPECT((Fixed32::from_int(300) * Fixed32::from_int(300)) == Fixed32::max_val());
    EXPECT((Fixed32::from_int(-300) * Fixed32::from_int(300)) == Fixed32::min_val());
    EXPECT((Fixed32::from_int(100) / Fixed32::zero()) == Fixed32::zero());
    EXPECT((Fixed32::from_int(1000) / Fixed32::from_raw(1)) == Fixed32::max_val());

    // Exact sign symmetry: (-a) * b == -(a * b)
    static constexpr int32_t kSymInputs[] = {
        0, 1, 17, 32768, 65536, 98304, 123456, 7654321
    };
    for (int32_t ra : kSymInputs) {
        for (int32_t rb : kSymInputs) {
            const Fixed32 a = Fixed32::from_raw(ra);
            const Fixed32 b = Fixed32::from_raw(rb);
            EXPECT(((-a) * b) == -(a * b));
            EXPECT((a * (-b)) == -(a * b));
        }
    }

    // mul_acc, min/max/clamp, compound ops
    EXPECT(aoa::math::mul_acc(Fixed32::from_int(3), Fixed32::from_int(4), Fixed32::half()) ==
           Fixed32::from_ratio(25, 2));
    EXPECT(aoa::math::mul_acc(Fixed32::max_val(), Fixed32::from_int(2), Fixed32::one()) ==
           Fixed32::max_val());

    Fixed32 x = Fixed32::from_int(2);
    x += Fixed32::half();
    EXPECT(x == Fixed32::from_ratio(5, 2));
    x -= Fixed32::one();
    EXPECT(x == Fixed32::from_ratio(3, 2));
    x *= Fixed32::from_int(4);
    EXPECT(x == Fixed32::from_int(6));
    x /= Fixed32::from_int(3);
    EXPECT(x == Fixed32::from_int(2));
    x /= Fixed32::zero();
    EXPECT(x == Fixed32::zero());

    EXPECT(aoa::math::min(Fixed32::from_int(-2), Fixed32::from_int(3)) == Fixed32::from_int(-2));
    EXPECT(aoa::math::max(Fixed32::from_int(-2), Fixed32::from_int(3)) == Fixed32::from_int(3));
    EXPECT(aoa::math::clamp(Fixed32::from_int(10), Fixed32::zero(), Fixed32::one()) == Fixed32::one());
    EXPECT(aoa::math::clamp(Fixed32::from_int(-1), Fixed32::zero(), Fixed32::one()) == Fixed32::zero());
}

void verify_isqrt64(uint64_t n) {
    const uint32_t r = aoa::math::isqrt64(n);
    const uint64_t r64 = static_cast<uint64_t>(r);
    EXPECT(r64 * r64 <= n);
    if (r < 0xFFFFFFFFu) {
        const uint64_t next = r64 + 1ULL;
        EXPECT(next * next > n);
    }
}

void test_isqrt64_and_sqrt_fx() {
    static constexpr uint64_t kEdges[] = {
        0ULL, 1ULL, 2ULL, 3ULL, 4ULL, 5ULL, 8ULL, 9ULL, 15ULL, 16ULL,
        255ULL, 256ULL, 65535ULL, 65536ULL, 65537ULL,
        0xFFFFFFFFULL, 0x100000000ULL, 0x123456789ABCDEF0ULL,
        0x7FFFFFFFFFFFFFFFULL, UINT64_MAX - 1ULL, UINT64_MAX
    };
    for (uint64_t n : kEdges) {
        verify_isqrt64(n);
    }
    for (uint32_t s = 0u; s < 64u; ++s) {
        const uint64_t p2 = 1ULL << s;
        verify_isqrt64(p2 - 1ULL);
        verify_isqrt64(p2);
        if (p2 < UINT64_MAX) {
            verify_isqrt64(p2 + 1ULL);
        }
    }

    // sqrt_fx
    EXPECT(aoa::math::sqrt_fx(Fixed32::from_int(-4)) == Fixed32::zero());
    EXPECT(aoa::math::sqrt_fx(Fixed32::zero()) == Fixed32::zero());
    EXPECT(aoa::math::sqrt_fx(Fixed32::one()) == Fixed32::one());
    EXPECT(aoa::math::sqrt_fx(Fixed32::from_int(4)) == Fixed32::from_int(2));
    EXPECT(aoa::math::sqrt_fx(Fixed32::from_int(9)) == Fixed32::from_int(3));
    EXPECT(aoa::math::sqrt_fx(Fixed32::from_ratio(1, 4)) == Fixed32::half());
    // sqrt(2) ~= 1.41421356 -> ~92681..92682
    const Fixed32 s2 = aoa::math::sqrt_fx(Fixed32::from_int(2));
    EXPECT(s2.raw() >= 92680 && s2.raw() <= 92683);
}

void test_trig_lut() {
    // Cardinal angles
    EXPECT(aoa::math::sin_brad(0u) == Fixed32::zero());
    EXPECT(aoa::math::sin_brad(16384u) == Fixed32::one());
    EXPECT(aoa::math::sin_brad(32768u) == Fixed32::zero());
    EXPECT(aoa::math::sin_brad(49152u) == -Fixed32::one());

    EXPECT(aoa::math::cos_brad(0u) == Fixed32::one());
    EXPECT(aoa::math::cos_brad(16384u) == Fixed32::zero());
    EXPECT(aoa::math::cos_brad(32768u) == -Fixed32::one());
    EXPECT(aoa::math::cos_brad(49152u) == Fixed32::zero());

    // Full 65536 brad sweep: symmetry + cos(a) == sin(a + 16384) + Pythagorean identity <= 0.002
    int64_t max_pyth_err = 0;
    for (uint32_t a = 0u; a < 65536u; ++a) {
        const uint16_t b = static_cast<uint16_t>(a);
        const uint16_t neg_b = static_cast<uint16_t>(65536u - a);
        const Fixed32 s = aoa::math::sin_brad(b);
        const Fixed32 c = aoa::math::cos_brad(b);
        EXPECT(c == aoa::math::sin_brad(static_cast<uint16_t>(b + 16384u)));
        EXPECT(s == -aoa::math::sin_brad(neg_b));

        const int64_t sq_sum = (static_cast<int64_t>(s.raw()) * s.raw() +
                                static_cast<int64_t>(c.raw()) * c.raw()) /
                               Fixed32::kScale;
        const int64_t err = (sq_sum >= Fixed32::kScale) ? (sq_sum - Fixed32::kScale)
                                                        : (Fixed32::kScale - sq_sum);
        if (err > max_pyth_err) {
            max_pyth_err = err;
        }
    }
    // 0.002 * 65536 = 131.072
    EXPECT(max_pyth_err <= 132);

    // atan2_brad: (0,0), axes, 8 octants, INT32_MIN safety
    EXPECT(aoa::math::atan2_brad(0, 0) == 0u);
    EXPECT(aoa::math::atan2_brad(0, 100) == 0u);
    EXPECT(aoa::math::atan2_brad(100, 0) == 16384u);
    EXPECT(aoa::math::atan2_brad(0, -100) == 32768u);
    EXPECT(aoa::math::atan2_brad(-100, 0) == 49152u);

    // Diagonals across all 4 quadrants (exact 45 deg = 8192 brads increments)
    EXPECT(aoa::math::atan2_brad(1000, 1000) == 8192u);
    EXPECT(aoa::math::atan2_brad(1000, -1000) == 24576u);
    EXPECT(aoa::math::atan2_brad(-1000, -1000) == 40960u);
    EXPECT(aoa::math::atan2_brad(-1000, 1000) == 57344u);

    // 8 octants ordering check around circle (step 22.5 deg = 4096 brads approx)
    struct OctantVec {
        int32_t y;
        int32_t x;
        uint16_t lo;
        uint16_t hi;
    };
    static constexpr OctantVec kOctants[] = {
        {100, 200, 3000u, 5500u},     // octant 0 (0..45 deg)
        {200, 100, 11000u, 13500u},   // octant 1 (45..90)
        {200, -100, 19000u, 22000u},  // octant 2 (90..135)
        {100, -200, 27000u, 30000u},  // octant 3 (135..180)
        {-100, -200, 35500u, 38500u}, // octant 4 (180..225)
        {-200, -100, 43500u, 46500u}, // octant 5 (225..270)
        {-200, 100, 52000u, 54500u},  // octant 6 (270..315)
        {-100, 200, 60000u, 62500u},  // octant 7 (315..360)
    };
    for (const auto& ov : kOctants) {
        const uint16_t ang = aoa::math::atan2_brad(ov.y, ov.x);
        EXPECT(ang >= ov.lo && ang <= ov.hi);
    }

    // INT32_MIN edge cases (no signed overflow UB)
    EXPECT(aoa::math::atan2_brad(INT32_MIN, 0) == 49152u);
    EXPECT(aoa::math::atan2_brad(0, INT32_MIN) == 32768u);
    EXPECT(aoa::math::atan2_brad(INT32_MIN, INT32_MIN) == 40960u);
    const uint16_t min_max = aoa::math::atan2_brad(INT32_MIN, INT32_MAX);
    EXPECT(min_max >= 57340u && min_max <= 57348u);

    // sin_fx / cos_fx / atan2_fx / rad_to_brad / brad_to_rad
    EXPECT(aoa::math::rad_to_brad(Fixed32::zero()) == 0u);
    EXPECT(aoa::math::brad_to_rad(0u) == Fixed32::zero());
    EXPECT(aoa::math::sin_fx(Fixed32::zero()) == Fixed32::zero());
    EXPECT(aoa::math::cos_fx(Fixed32::zero()) == Fixed32::one());
    EXPECT(aoa::math::sin_fx(Fixed32::half_pi()).raw() >= 65530);
    const Fixed32 at_pi_4 = aoa::math::atan2_fx(Fixed32::one(), Fixed32::one());
    // pi/4 ~= 51472
    EXPECT(at_pi_4.raw() >= 51465 && at_pi_4.raw() <= 51479);
}

void test_rng() {
    // Seed 0 substitutes non-zero kDefaultSeed
    XorShift64Star rng0(0ULL);
    EXPECT(rng0.state() == XorShift64Star::kDefaultSeed);
    EXPECT(rng0.state() != 0ULL);

    XorShift64Star rng_def;
    EXPECT(rng0.next_u64() == rng_def.next_u64());

    rng0.seed(0ULL);
    EXPECT(rng0.state() == XorShift64Star::kDefaultSeed);

    // Reproducibility
    XorShift64Star a(0x123456789ABCDEF0ULL);
    XorShift64Star b(0x123456789ABCDEF0ULL);
    for (int i = 0; i < 64; ++i) {
        EXPECT(a.next_u64() == b.next_u64());
    }

    // range_u32(0) == 0, bounds & uniformity sanity
    EXPECT(a.range_u32(0u) == 0u);
    uint32_t buckets[8] = {};
    for (int i = 0; i < 8000; ++i) {
        const uint32_t v = a.range_u32(8u);
        EXPECT(v < 8u);
        ++buckets[v];
    }
    for (uint32_t count : buckets) {
        EXPECT(count > 800u && count < 1200u);
    }

    // range_fx edge cases & bounds
    const Fixed32 lo = Fixed32::from_int(-5);
    const Fixed32 hi = Fixed32::from_int(7);
    EXPECT(a.range_fx(hi, lo) == hi);
    EXPECT(a.range_fx(lo, lo) == lo);
    for (int i = 0; i < 2000; ++i) {
        const Fixed32 r = a.range_fx(lo, hi);
        EXPECT(r >= lo && r < hi);
    }
}

void test_xxh64() {
    // Official empty test vectors
    EXPECT(aoa::math::xxh64("", 0u, 0ULL) == 0xEF46DB3751D8E999ULL);
    EXPECT(aoa::math::xxh64("", 0u, 0x9E3779B1ULL) == 0xAC75FDA2929B17EFULL);
    EXPECT(aoa::math::xxh64("", 0u, 0x9E3779B185EBCA87ULL) == 0x6EC6D05F61C7E7A7ULL);

    // nullptr + 0-length safety
    EXPECT(aoa::math::xxh64(nullptr, 0u, 0ULL) == 0xEF46DB3751D8E999ULL);
    EXPECT(aoa::math::xxh64(nullptr, 0u, 0x9E3779B1ULL) == 0xAC75FDA2929B17EFULL);
    {
        XXH64State s(0ULL);
        s.update(nullptr, 0u);
        EXPECT(s.digest() == 0xEF46DB3751D8E999ULL);
    }

    // Official Yann Collet byteGen sanity vectors (len 1 and len 14)
    {
        constexpr uint64_t kPrime64_1 = 0x9E3779B185EBCA87ULL;
        uint64_t byte_gen = 0x9E3779B1ULL;
        uint8_t sanity[16] = {};
        for (size_t i = 0; i < sizeof(sanity); ++i) {
            sanity[i] = static_cast<uint8_t>(byte_gen >> 56);
            byte_gen *= kPrime64_1;
        }
        EXPECT(aoa::math::xxh64(sanity, 1u, 0ULL) == 0xE934A84ADB052768ULL);
        EXPECT(aoa::math::xxh64(sanity, 14u, 0ULL) == 0xB89B3598E0BD0A0AULL);
    }

    // SPEC.md buffer: buf[i] = (i * PRIME32_1) & 0xFF across lengths 0, 1, 4, 8, 14, 31, 32, 33, 100, 1000
    constexpr uint32_t kPrime32_1 = 0x9E3779B1u;
    std::vector<uint8_t> buf(1024u);
    for (size_t i = 0; i < buf.size(); ++i) {
        buf[i] = static_cast<uint8_t>((static_cast<uint32_t>(i) * kPrime32_1) & 0xFFu);
    }

    struct HashVector {
        size_t len;
        uint64_t expected_seed0;
        uint64_t expected_seed_p32;
    };
    static constexpr HashVector kVectors[] = {
        {0u,    0xEF46DB3751D8E999ULL, 0xAC75FDA2929B17EFULL},
        {1u,    0xE934A84ADB052768ULL, 0x5014607643A9B4C3ULL},
        {4u,    0x54C88999E38F35DDULL, 0xF2E1658E94C0917EULL},
        {8u,    0xB4A75DFB0FFF4F4AULL, 0x756ECB4DD9BD0258ULL},
        {14u,   0x70F546D820350BBEULL, 0xA56859944667482EULL},
        {31u,   0xDD4AD1D39BEA8AECULL, 0x5F0ACF4734F07EA2ULL},
        {32u,   0x647CD9F025EF3381ULL, 0x7C196D03B4185F58ULL},
        {33u,   0x7034FA22A2DA9132ULL, 0xA893750BA9AA8E07ULL},
        {100u,  0x32EB11A1BBCCE185ULL, 0xF6887A6299E53B90ULL},
        {1000u, 0x667361094C4C1629ULL, 0x1B886586BA414FCBULL},
    };

    static constexpr size_t kChunks[] = {1u, 7u, 32u, 19u};
    for (const auto& v : kVectors) {
        EXPECT(aoa::math::xxh64(buf.data(), v.len, 0ULL) == v.expected_seed0);
        EXPECT(aoa::math::xxh64(buf.data(), v.len, kPrime32_1) == v.expected_seed_p32);

        // Streaming chunk equivalence (1-byte, 7-byte, 32-byte, mixed chunks)
        for (size_t chunk_sz : kChunks) {
            XXH64State st(0ULL);
            size_t off = 0u;
            while (off < v.len) {
                const size_t step = (v.len - off < chunk_sz) ? (v.len - off) : chunk_sz;
                st.update(buf.data() + off, step);
                off += step;
            }
            EXPECT(st.digest() == v.expected_seed0);
            // Calling digest() twice must not mutate streaming state
            EXPECT(st.digest() == v.expected_seed0);
        }

        // Mixed varying chunk sizes + reset() reuse
        XXH64State mixed(123ULL);
        mixed.update(buf.data(), v.len);
        mixed.reset(kPrime32_1);
        size_t off = 0u;
        size_t pattern_idx = 0u;
        static constexpr size_t kPattern[] = {3u, 11u, 29u, 64u, 0u, 5u};
        while (off < v.len) {
            const size_t req = kPattern[pattern_idx % 6u];
            const size_t step = (v.len - off < req) ? (v.len - off) : req;
            mixed.update(buf.data() + off, step);
            off += step;
            ++pattern_idx;
        }
        EXPECT(mixed.digest() == v.expected_seed_p32);
    }
}

} // namespace

int main() {
    test_fixed32();
    test_isqrt64_and_sqrt_fx();
    test_trig_lut();
    test_rng();
    test_xxh64();
    return (g_failures == 0) ? 0 : 1;
}
