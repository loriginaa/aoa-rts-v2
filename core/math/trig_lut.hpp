#ifndef AOA_MATH_TRIG_LUT_HPP
#define AOA_MATH_TRIG_LUT_HPP

#include <cstdint>
#include "fixed32.hpp"

namespace aoa {
namespace math {

Fixed32 sin_brad(uint16_t angle) noexcept;
Fixed32 cos_brad(uint16_t angle) noexcept;
uint16_t atan2_brad(int32_t y, int32_t x) noexcept;

uint16_t rad_to_brad(Fixed32 rad) noexcept;
Fixed32 brad_to_rad(uint16_t brad) noexcept;

Fixed32 sin_fx(Fixed32 rad) noexcept;
Fixed32 cos_fx(Fixed32 rad) noexcept;
Fixed32 atan2_fx(Fixed32 y, Fixed32 x) noexcept;

} // namespace math
} // namespace aoa

#endif // AOA_MATH_TRIG_LUT_HPP
