#ifndef AOA_MATH_FIXED32_HPP
#define AOA_MATH_FIXED32_HPP

#include <cstdint>

namespace aoa {
namespace math {

class Fixed32 {
public:
    static constexpr int32_t kFracBits = 16;
    static constexpr int32_t kScale = 65536;

    constexpr Fixed32() noexcept : raw_(0) {}

    static constexpr Fixed32 from_raw(int32_t raw) noexcept {
        return Fixed32(raw, RawTag{});
    }

    static constexpr Fixed32 from_int(int32_t v) noexcept {
        return from_raw(saturate_i32(static_cast<int64_t>(v) * kScale));
    }

    static constexpr Fixed32 from_ratio(int64_t num, int64_t den) noexcept {
        if (den == 0 || num == 0) {
            return zero();
        }
        const bool neg = (num < 0) != (den < 0);
        const uint64_t anum = (num < 0)
            ? (0ULL - static_cast<uint64_t>(num))
            : static_cast<uint64_t>(num);
        const uint64_t aden = (den < 0)
            ? (0ULL - static_cast<uint64_t>(den))
            : static_cast<uint64_t>(den);
        const uint64_t q = anum / aden;
        const uint64_t rem = anum % aden;
        if (q > 32768ULL) {
            return neg ? min_val() : max_val();
        }

        uint64_t frac = 0;
        if (rem <= (UINT64_MAX >> 16)) {
            frac = (rem << 16) / aden;
        } else {
            uint64_t r = rem;
            for (int i = 0; i < 16; ++i) {
                frac <<= 1;
                if (r >= aden - r) {
                    r = r - (aden - r);
                    frac |= 1ULL;
                } else {
                    r <<= 1;
                }
            }
        }

        const uint64_t mag = (q << 16) + frac;
        if (neg) {
            if (mag >= 2147483648ULL) {
                return min_val();
            }
            return from_raw(-static_cast<int32_t>(mag));
        }
        if (mag >= 2147483647ULL) {
            return max_val();
        }
        return from_raw(static_cast<int32_t>(mag));
    }

    static constexpr Fixed32 zero() noexcept { return from_raw(0); }
    static constexpr Fixed32 one() noexcept { return from_raw(kScale); }
    static constexpr Fixed32 half() noexcept { return from_raw(kScale / 2); }
    static constexpr Fixed32 pi() noexcept { return from_raw(205887); }
    static constexpr Fixed32 two_pi() noexcept { return from_raw(411775); }
    static constexpr Fixed32 half_pi() noexcept { return from_raw(102944); }
    static constexpr Fixed32 min_val() noexcept { return from_raw(INT32_MIN); }
    static constexpr Fixed32 max_val() noexcept { return from_raw(INT32_MAX); }

    static constexpr int32_t saturate_i32(int64_t v) noexcept {
        if (v > static_cast<int64_t>(INT32_MAX)) {
            return INT32_MAX;
        }
        if (v < static_cast<int64_t>(INT32_MIN)) {
            return INT32_MIN;
        }
        return static_cast<int32_t>(v);
    }

    constexpr int32_t raw() const noexcept { return raw_; }

    constexpr int32_t trunc_int() const noexcept {
        return static_cast<int32_t>(static_cast<int64_t>(raw_) / kScale);
    }

    constexpr int32_t floor_int() const noexcept {
        const int64_t r = static_cast<int64_t>(raw_);
        int64_t q = r / kScale;
        if ((r % kScale) < 0) {
            --q;
        }
        return static_cast<int32_t>(q);
    }

    constexpr int32_t round_int() const noexcept {
        const int64_t r = static_cast<int64_t>(raw_);
        return (r >= 0)
            ? static_cast<int32_t>((r + 32768) / kScale)
            : static_cast<int32_t>(-((-r + 32768) / kScale));
    }

    constexpr Fixed32 abs() const noexcept {
        return (raw_ < 0) ? -(*this) : *this;
    }

    constexpr Fixed32 operator+() const noexcept {
        return *this;
    }

    constexpr Fixed32 operator-() const noexcept {
        return from_raw(saturate_i32(-static_cast<int64_t>(raw_)));
    }

    constexpr Fixed32& operator+=(Fixed32 rhs) noexcept {
        raw_ = saturate_i32(static_cast<int64_t>(raw_) + static_cast<int64_t>(rhs.raw_));
        return *this;
    }

    constexpr Fixed32& operator-=(Fixed32 rhs) noexcept {
        raw_ = saturate_i32(static_cast<int64_t>(raw_) - static_cast<int64_t>(rhs.raw_));
        return *this;
    }

    constexpr Fixed32& operator*=(Fixed32 rhs) noexcept {
        const int64_t prod = static_cast<int64_t>(raw_) * static_cast<int64_t>(rhs.raw_);
        raw_ = saturate_i32(prod / kScale);
        return *this;
    }

    constexpr Fixed32& operator/=(Fixed32 rhs) noexcept {
        if (rhs.raw_ == 0) {
            raw_ = 0;
        } else {
            const int64_t num = static_cast<int64_t>(raw_) * kScale;
            raw_ = saturate_i32(num / static_cast<int64_t>(rhs.raw_));
        }
        return *this;
    }

private:
    struct RawTag {};
    constexpr Fixed32(int32_t raw, RawTag) noexcept : raw_(raw) {}

    int32_t raw_;
};

constexpr Fixed32 operator+(Fixed32 a, Fixed32 b) noexcept {
    return Fixed32::from_raw(
        Fixed32::saturate_i32(static_cast<int64_t>(a.raw()) + static_cast<int64_t>(b.raw())));
}

constexpr Fixed32 operator-(Fixed32 a, Fixed32 b) noexcept {
    return Fixed32::from_raw(
        Fixed32::saturate_i32(static_cast<int64_t>(a.raw()) - static_cast<int64_t>(b.raw())));
}

constexpr Fixed32 operator*(Fixed32 a, Fixed32 b) noexcept {
    return Fixed32::from_raw(
        Fixed32::saturate_i32((static_cast<int64_t>(a.raw()) * static_cast<int64_t>(b.raw())) / Fixed32::kScale));
}

constexpr Fixed32 operator/(Fixed32 a, Fixed32 b) noexcept {
    if (b.raw() == 0) {
        return Fixed32::zero();
    }
    return Fixed32::from_raw(
        Fixed32::saturate_i32((static_cast<int64_t>(a.raw()) * Fixed32::kScale) / static_cast<int64_t>(b.raw())));
}

constexpr Fixed32 mul_acc(Fixed32 a, Fixed32 b, Fixed32 c) noexcept {
    const int64_t num = static_cast<int64_t>(a.raw()) * static_cast<int64_t>(b.raw()) +
                        static_cast<int64_t>(c.raw()) * Fixed32::kScale;
    return Fixed32::from_raw(Fixed32::saturate_i32(num / Fixed32::kScale));
}

constexpr Fixed32 abs(Fixed32 a) noexcept {
    return a.abs();
}

constexpr Fixed32 min(Fixed32 a, Fixed32 b) noexcept {
    return (a.raw() < b.raw()) ? a : b;
}

constexpr Fixed32 max(Fixed32 a, Fixed32 b) noexcept {
    return (a.raw() > b.raw()) ? a : b;
}

constexpr Fixed32 clamp(Fixed32 x, Fixed32 lo, Fixed32 hi) noexcept {
    return (x.raw() < lo.raw()) ? lo : ((x.raw() > hi.raw()) ? hi : x);
}

constexpr bool operator==(Fixed32 a, Fixed32 b) noexcept { return a.raw() == b.raw(); }
constexpr bool operator!=(Fixed32 a, Fixed32 b) noexcept { return a.raw() != b.raw(); }
constexpr bool operator<(Fixed32 a, Fixed32 b) noexcept { return a.raw() < b.raw(); }
constexpr bool operator<=(Fixed32 a, Fixed32 b) noexcept { return a.raw() <= b.raw(); }
constexpr bool operator>(Fixed32 a, Fixed32 b) noexcept { return a.raw() > b.raw(); }
constexpr bool operator>=(Fixed32 a, Fixed32 b) noexcept { return a.raw() >= b.raw(); }

} // namespace math
} // namespace aoa

#endif // AOA_MATH_FIXED32_HPP
