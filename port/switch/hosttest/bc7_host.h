// hosttest/bc7_host.h - llvmpipe unpacks BC7 for every texel it reads, and a frame takes seconds. BAR_HD_DECODE=1 unpacks
// the HD textures once, to RGBA8. Only mode 6, the one scripts/make-hd-textures.py writes. Not in the Switch build.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <vector>

inline bool bc7_host_decode_wanted() {
    static const bool wanted = std::getenv("BAR_HD_DECODE") != nullptr;
    return wanted;
}

inline std::vector<uint32_t> bc7_host_decode(const uint8_t* data, int width, int height) {
    static const int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    std::vector<uint32_t> out(static_cast<size_t>(width) * height);
    for (int y = 0; y < height; y += 4) {
        for (int x = 0; x < width; x += 4, data += 16) {
            int at = 7;
            auto bits = [&](int n) {
                uint32_t v = 0;
                for (int i = 0; i < n; i++, at++) {
                    v |= ((data[at >> 3] >> (at & 7)) & 1u) << i;
                }
                return static_cast<int>(v);
            };
            int ends[4][2];
            for (auto& channel : ends) {
                channel[0] = bits(7) * 2;
                channel[1] = bits(7) * 2;
            }
            const int p0 = bits(1), p1 = bits(1);
            for (int i = 0; i < 16; i++) {
                const int w = kWeights[bits(i == 0 ? 3 : 4)];
                uint32_t texel = 0;
                for (int c = 0; c < 4; c++) {
                    texel |= static_cast<uint32_t>(((64 - w) * (ends[c][0] + p0) + w * (ends[c][1] + p1) + 32) >> 6) << (8 * c);
                }
                if (x + i % 4 < width && y + i / 4 < height) {
                    out[static_cast<size_t>(y + i / 4) * width + x + i % 4] = texel;
                }
            }
        }
    }
    return out;
}
