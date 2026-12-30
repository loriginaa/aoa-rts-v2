#include "xxh64.hpp"
#include <cstring>

namespace aoa {
namespace math {
namespace {

constexpr uint64_t kPrime1 = 0x9E3779B185EBCA87ULL;
constexpr uint64_t kPrime2 = 0xC2B2AE3D27D4EB4FULL;
constexpr uint64_t kPrime3 = 0x165667B19E3779F9ULL;
constexpr uint64_t kPrime4 = 0x85EBCA77C2B2AE63ULL;
constexpr uint64_t kPrime5 = 0x27D4EB2F165667C5ULL;

inline uint32_t read_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t read_le64(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(p[0]) |
           (static_cast<uint64_t>(p[1]) << 8) |
           (static_cast<uint64_t>(p[2]) << 16) |
           (static_cast<uint64_t>(p[3]) << 24) |
           (static_cast<uint64_t>(p[4]) << 32) |
           (static_cast<uint64_t>(p[5]) << 40) |
           (static_cast<uint64_t>(p[6]) << 48) |
           (static_cast<uint64_t>(p[7]) << 56);
}

inline uint64_t rotl64(uint64_t x, int r) noexcept {
    return (x << r) | (x >> (64 - r));
}

inline uint64_t xxh64_round(uint64_t acc, uint64_t input) noexcept {
    acc += input * kPrime2;
    acc = rotl64(acc, 31);
    acc *= kPrime1;
    return acc;
}

inline uint64_t xxh64_merge_round(uint64_t acc, uint64_t val) noexcept {
    val = xxh64_round(0ULL, val);
    acc ^= val;
    acc = acc * kPrime1 + kPrime4;
    return acc;
}

inline uint64_t xxh64_avalanche(uint64_t h) noexcept {
    h ^= h >> 33;
    h *= kPrime2;
    h ^= h >> 29;
    h *= kPrime3;
    h ^= h >> 32;
    return h;
}

uint64_t xxh64_finalize(uint64_t h, const uint8_t* p, size_t len) noexcept {
    while (len >= 8u) {
        const uint64_t k1 = xxh64_round(0ULL, read_le64(p));
        h ^= k1;
        h = rotl64(h, 27) * kPrime1 + kPrime4;
        p += 8;
        len -= 8u;
    }
    if (len >= 4u) {
        h ^= static_cast<uint64_t>(read_le32(p)) * kPrime1;
        h = rotl64(h, 23) * kPrime2 + kPrime3;
        p += 4;
        len -= 4u;
    }
    while (len > 0u) {
        h ^= static_cast<uint64_t>(*p) * kPrime5;
        h = rotl64(h, 11) * kPrime1;
        ++p;
        --len;
    }
    return xxh64_avalanche(h);
}

} // namespace

uint64_t xxh64(const void* data, size_t len, uint64_t seed) noexcept {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    const size_t orig_len = (p == nullptr) ? 0u : len;
    size_t rem = orig_len;
    uint64_t h = 0;

    if (orig_len >= 32u) {
        const uint8_t* const end = p + orig_len;
        const uint8_t* const limit = end - 32;
        uint64_t v1 = seed + kPrime1 + kPrime2;
        uint64_t v2 = seed + kPrime2;
        uint64_t v3 = seed;
        uint64_t v4 = seed - kPrime1;

        do {
            v1 = xxh64_round(v1, read_le64(p));
            v2 = xxh64_round(v2, read_le64(p + 8));
            v3 = xxh64_round(v3, read_le64(p + 16));
            v4 = xxh64_round(v4, read_le64(p + 24));
            p += 32;
        } while (p <= limit);

        h = rotl64(v1, 1) + rotl64(v2, 7) + rotl64(v3, 12) + rotl64(v4, 18);
        h = xxh64_merge_round(h, v1);
        h = xxh64_merge_round(h, v2);
        h = xxh64_merge_round(h, v3);
        h = xxh64_merge_round(h, v4);
        rem = static_cast<size_t>(end - p);
    } else {
        h = seed + kPrime5;
    }

    h += static_cast<uint64_t>(orig_len);
    return xxh64_finalize(h, p, rem);
}

XXH64State::XXH64State(uint64_t seed) noexcept
    : total_len_(0ULL), v1_(0ULL), v2_(0ULL), v3_(0ULL), v4_(0ULL), mem_{}, memsize_(0u) {
    reset(seed);
}

void XXH64State::reset(uint64_t seed) noexcept {
    total_len_ = 0ULL;
    v1_ = seed + kPrime1 + kPrime2;
    v2_ = seed + kPrime2;
    v3_ = seed;
    v4_ = seed - kPrime1;
    std::memset(mem_, 0, sizeof(mem_));
    memsize_ = 0u;
}

void XXH64State::update(const void* data, size_t len) noexcept {
    if (data == nullptr || len == 0u) {
        return;
    }

    const uint8_t* p = static_cast<const uint8_t*>(data);
    const uint8_t* const end = p + len;
    total_len_ += static_cast<uint64_t>(len);

    if (static_cast<size_t>(memsize_) + len < 32u) {
        std::memcpy(mem_ + memsize_, p, len);
        memsize_ += static_cast<uint32_t>(len);
        return;
    }

    if (memsize_ > 0u) {
        const size_t fill = 32u - static_cast<size_t>(memsize_);
        std::memcpy(mem_ + memsize_, p, fill);
        v1_ = xxh64_round(v1_, read_le64(mem_));
        v2_ = xxh64_round(v2_, read_le64(mem_ + 8));
        v3_ = xxh64_round(v3_, read_le64(mem_ + 16));
        v4_ = xxh64_round(v4_, read_le64(mem_ + 24));
        p += fill;
        memsize_ = 0u;
    }

    while (p + 32 <= end) {
        v1_ = xxh64_round(v1_, read_le64(p));
        v2_ = xxh64_round(v2_, read_le64(p + 8));
        v3_ = xxh64_round(v3_, read_le64(p + 16));
        v4_ = xxh64_round(v4_, read_le64(p + 24));
        p += 32;
    }

    if (p < end) {
        const size_t rem = static_cast<size_t>(end - p);
        std::memcpy(mem_, p, rem);
        memsize_ = static_cast<uint32_t>(rem);
    }
}

uint64_t XXH64State::digest() const noexcept {
    uint64_t h = 0;
    if (total_len_ >= 32ULL) {
        h = rotl64(v1_, 1) + rotl64(v2_, 7) + rotl64(v3_, 12) + rotl64(v4_, 18);
        h = xxh64_merge_round(h, v1_);
        h = xxh64_merge_round(h, v2_);
        h = xxh64_merge_round(h, v3_);
        h = xxh64_merge_round(h, v4_);
    } else {
        h = v3_ + kPrime5;
    }
    h += total_len_;
    return xxh64_finalize(h, mem_, static_cast<size_t>(memsize_));
}

} // namespace math
} // namespace aoa
