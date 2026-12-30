#ifndef AOA_MATH_XXH64_HPP
#define AOA_MATH_XXH64_HPP

#include <cstddef>
#include <cstdint>

namespace aoa {
namespace math {

uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0ULL) noexcept;

class XXH64State {
public:
    explicit XXH64State(uint64_t seed = 0ULL) noexcept;

    void reset(uint64_t seed = 0ULL) noexcept;
    void update(const void* data, size_t len) noexcept;
    uint64_t digest() const noexcept;

private:
    uint64_t total_len_;
    uint64_t v1_;
    uint64_t v2_;
    uint64_t v3_;
    uint64_t v4_;
    uint8_t mem_[32];
    uint32_t memsize_;
};

} // namespace math
} // namespace aoa

#endif // AOA_MATH_XXH64_HPP
