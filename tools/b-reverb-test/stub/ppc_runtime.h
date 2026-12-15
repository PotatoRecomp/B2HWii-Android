#pragma once
#include <cmath>
#include <cstdint>
inline int32_t PpcClampIntegerWordInline(double value) {
    if (std::isnan(value)) return static_cast<int32_t>(0x80000000u);
    if (value >= 2147483647.0) return 2147483647;
    if (value <= -2147483648.0) return static_cast<int32_t>(0x80000000u);
    return static_cast<int32_t>(value);
}
