// bar_gyro.h - steering by tilting the controller: what a player has chosen for one of the control profiles.
// Shared by the game's pages (bar_controller.cpp, bar_menus.cpp), settings.ini and port/switch/platform/input_switch.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bar {

struct Gyro {
    static constexpr int kLevels = 10;          // of the sensitivity and of the dead zone
    static constexpr int kStickMax = 80;        // the N64 stick's usable range

    bool on = false;
    int sensitivity = 6;                        // 1 to 10
    int dead_zone = 1;                          // 0 to 10, in degrees
    bool precise = false;                       // finer near the centre
    bool inverted = false;
    bool stick = true;                          // the left stick steers as well
    int centre = 0;                             // the tilt that is straight ahead, in degrees

    // How many degrees of tilt are full lock.
    int full_lock() const {
        constexpr int kDegrees[kLevels] = {60, 50, 42, 35, 30, 25, 21, 17, 14, 12};
        return kDegrees[std::clamp(sensitivity, 1, kLevels) - 1];
    }

    // The stick's place, -80 to 80, that a tilt stands for.
    int steer(float degrees) const {
        const float turned = (degrees - (float)centre) * (inverted ? -1.0f : 1.0f), dead = (float)dead_zone;
        float t = std::clamp((std::fabs(turned) - dead) / ((float)full_lock() - dead), 0.0f, 1.0f);
        if (precise) t = std::pow(t, 1.7f);
        return (int)std::lround(std::copysign(t * (float)kStickMax, turned));
    }

    // In one number, 0 for nothing.
    uint32_t pack() const {
        return 0x80000000u | (on ? 1u : 0u) | (uint32_t)sensitivity << 1 | (uint32_t)dead_zone << 5 | (inverted ? 0x200u : 0u) |
               (precise ? 0x400u : 0u) | (stick ? 0u : 0x800u) | (uint32_t)(uint8_t)(int8_t)centre << 16;
    }
    static Gyro unpack(uint32_t v) {
        Gyro g;
        if ((v & 0x80000000u) == 0) return g;
        g.on = (v & 1u) != 0;
        g.sensitivity = std::clamp((int)(v >> 1 & 15u), 1, kLevels);
        g.dead_zone = std::clamp((int)(v >> 5 & 15u), 0, kLevels);
        g.inverted = (v & 0x200u) != 0;
        g.precise = (v & 0x400u) != 0;
        g.stick = (v & 0x800u) == 0;
        g.centre = std::clamp((int)(int8_t)(uint8_t)(v >> 16), -45, 45);
        return g;
    }
    // The level nearest to an angle, for settings.ini's old wheel_angle.
    static int level_for(int degrees) {
        int best = 1;
        for (int level = 1; level <= kLevels; level++) {
            Gyro a, b;
            a.sensitivity = level;
            b.sensitivity = best;
            if (std::abs(a.full_lock() - degrees) < std::abs(b.full_lock() - degrees)) best = level;
        }
        return best;
    }
};

}
