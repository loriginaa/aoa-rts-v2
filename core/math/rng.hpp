#ifndef AOA_MATH_RNG_HPP
#define AOA_MATH_RNG_HPP

#include <cstdint>
#include "fixed32.hpp"

namespace aoa {
namespace math {

class XorShift64Star {
public:
    static constexpr uint64_t kDefaultSeed = 0x9E3779B97F4A7C15ULL;

    explicit constexpr XorShift64Star(uint64_t s = kDefaultSeed) noexcept
        : state_(s == 0ULL ? kDefaultSeed : s) {}

    constexpr void seed(uint64_t s) noexcept {
        state_ = (s == 0ULL) ? kDefaultSeed : s;
    }

    constexpr uint64_t state() const noexcept {
        return state_;
    }

    constexpr uint64_t next_u64() noexcept {
        uint64_t x = state_;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state_ = x;
        return x * 0x2545F4914F6CDD1DULL;
    }

    constexpr uint32_t next_u32() noexcept {
        return static_cast<uint32_t>(next_u64() >> 32);
    }

    uint32_t range_u32(uint32_t upper_exclusive) noexcept {
        if (upper_exclusive == 0u) {
            return 0u;
        }
        uint64_t x = next_u32();
        uint64_t m = x * static_cast<uint64_t>(upper_exclusive);
        uint32_t l = static_cast<uint32_t>(m);
        if (l < upper_exclusive) {
            const uint32_t t = static_cast<uint32_t>(
                (0x100000000ULL - static_cast<uint64_t>(upper_exclusive)) %
                static_cast<uint64_t>(upper_exclusive));
            while (l < t) {
                x = next_u32();
                m = x * static_cast<uint64_t>(upper_exclusive);
                l = static_cast<uint32_t>(m);
            }
        }
        return static_cast<uint32_t>(m >> 32);
    }

    Fixed32 range_fx(Fixed32 lo, Fixed32 hi) noexcept {
        if (lo >= hi) {
            return lo;
        }
        const uint32_t span = static_cast<uint32_t>(
            static_cast<int64_t>(hi.raw()) - static_cast<int64_t>(lo.raw()));
        const uint32_t offset = range_u32(span);
        return Fixed32::from_raw(
            static_cast<int32_t>(static_cast<int64_t>(lo.raw()) + static_cast<int64_t>(offset)));
    }

private:
    uint64_t state_;
};

} // namespace math
} // namespace aoa

#endif // AOA_MATH_RNG_HPP
