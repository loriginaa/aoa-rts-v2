#ifndef AOA_MATH_ISQRT64_HPP
#define AOA_MATH_ISQRT64_HPP

#include <cstdint>
#include "fixed32.hpp"

namespace aoa {
namespace math {

constexpr uint32_t isqrt64(uint64_t n) noexcept {
    uint64_t rem = 0;
    uint64_t root = 0;
    for (int i = 31; i >= 0; --i) {
        rem = (rem << 2) | ((n >> (i * 2)) & 3ULL);
        const uint64_t trial = (root << 2) | 1ULL;
        root <<= 1;
        if (rem >= trial) {
            rem -= trial;
            root |= 1ULL;
        }
    }
    return static_cast<uint32_t>(root);
}

constexpr Fixed32 sqrt_fx(Fixed32 x) noexcept {
    if (x.raw() <= 0) {
        return Fixed32::zero();
    }
    const uint64_t scaled = static_cast<uint64_t>(x.raw()) << 16;
    const uint32_t r = isqrt64(scaled);
    return Fixed32::from_raw(static_cast<int32_t>(r));
}

} // namespace math
} // namespace aoa

#endif // AOA_MATH_ISQRT64_HPP
