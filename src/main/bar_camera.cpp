// bar_camera.cpp - the Switch build's right stick: turns the race camera around the car.
//
// The game's race cameras (module cam) are an orbit: every frame func_cam_00401B2C sets the yaw
// (+0x150), pitch (+0x154), roll (+0x158) and distance (+0x15C) it wants relative to the car, checks
// the line of sight and the ground for that place, and func_cam_00402934 eases the shown camera there
// and builds its matrix, from which the culling follows. The hook (scripts/fix-recompiled.sh, rule N)
// adds the stick's turn after the first step, so all the rest - not going through walls, easing,
// drawing what the new direction needs - is the game's own.
//
// As in driving games: the stick looks to a side, a quarter turn at most, or a little up and down, and
// the view goes back behind the car as soon as the stick is let go. On other platforms the hook does
// nothing.
#include <cstdint>

#include "recomp.h"

#if defined(__SWITCH__)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

// port/switch/platform/input_switch.cpp: -1..1 each, right and up positive.
extern "C" void bar_nx_right_stick(int port, float* x, float* y);

namespace {
    constexpr uint32_t kFrameSeconds = 0x80025D70;      // gGameSettings + 0x80, f32
    constexpr float kYawSpeed = 2.8f, kPitchSpeed = 0.6f;   // radians a second at full stick
    constexpr float kSide = 1.5707963f;                 // to each side
    constexpr float kLowest = -0.12f, kHighest = 0.45f; // pitch added to the camera's own
    constexpr float kReturnRate = 10.0f;                // of the way back per second: 95 % in 0.3 s

    struct View {
        float yaw = 0.0f, pitch = 0.0f;
        std::chrono::steady_clock::time_point last{};
    } g_view[4];

    float get_float(uint8_t* rdram, gpr base, int offset) {
        const int32_t bits = MEM_W(offset, base);
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    void put_float(uint8_t* rdram, gpr base, int offset, float v) {
        int32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        MEM_W(offset, base) = bits;
    }
    // Slow for small corrections, full speed at the edge.
    float curve(float v) { return v * std::fabs(v); }
}

extern "C" void bar_camera_turn(uint8_t* rdram, unsigned camera_address) {
    const gpr camera = (gpr)(int32_t)camera_address;
    const int port = MEM_H(0x2, camera);
    if (port < 0 || port >= 4) {
        return;
    }
    View& view = g_view[port];
    const auto now = std::chrono::steady_clock::now();
    if (now - view.last > std::chrono::milliseconds(500)) {
        view = {};   // a new race, or back from the pause menu
    }
    view.last = now;

    float x = 0.0f, y = 0.0f;
    bar_nx_right_stick(port, &x, &y);
    const float seconds = std::clamp(get_float(rdram, (gpr)(int32_t)kFrameSeconds, 0), 0.0f, 0.1f);
    if (x != 0.0f || y != 0.0f) {
        view.yaw = std::clamp(view.yaw - curve(x) * kYawSpeed * seconds, -kSide, kSide);
        view.pitch = std::clamp(view.pitch - curve(y) * kPitchSpeed * seconds, kLowest, kHighest);
    } else {
        const float left = std::exp(-kReturnRate * seconds);
        view.yaw = std::fabs(view.yaw) < 0.002f ? 0.0f : view.yaw * left;
        view.pitch = std::fabs(view.pitch) < 0.002f ? 0.0f : view.pitch * left;
    }
    if (view.yaw != 0.0f || view.pitch != 0.0f) {
        put_float(rdram, camera, 0x150, get_float(rdram, camera, 0x150) + view.yaw);
        put_float(rdram, camera, 0x154, get_float(rdram, camera, 0x154) + view.pitch);
    }
}

#else

extern "C" void bar_camera_turn(uint8_t*, unsigned) {}

#endif
