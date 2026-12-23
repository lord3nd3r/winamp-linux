#pragma once

#include <cstdint>

// Both processes run locally on x86. Use fixed-width fields across the
// 32/64-bit boundary and one complete AVS waveform per render request.
namespace Avs {
constexpr int width = 192;
constexpr int height = 132;
constexpr int samples = 576;
constexpr int frameBytes = width * height * 4;

struct Wave {
    uint32_t rate;
    float left[samples];
    float right[samples];
};
static_assert(sizeof(Wave) == 4 + samples * 8);
}
