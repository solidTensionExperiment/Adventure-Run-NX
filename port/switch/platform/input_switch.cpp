// platform/input_switch.cpp - Switch controllers -> the four N64 controller ports.
//
// The pads are sampled on the main thread (input_poll, from update_gfx). Each port's state is
// packed into one atomic word, so the game thread - which reads controllers through BAR's raw SI
// path (src/main/os_unimpl_stubs.cpp -> bar_poll_keyboard) and through ultramodern's get_input -
// never touches libnx's pad state concurrently.
//
// Every Switch button is an N64 button of its own, so that the game's Custom list can assign each of
// them; what they do in a race is the pattern chosen in the game (src/main/bar_controller.cpp, which
// has the same table the other way round):
//   A -> A    B -> B    X -> C-Up    Y -> C-Left    - -> C-Down    + -> Start
//   L -> L    R -> R    ZL -> Z    ZR -> C-Right    D-pad -> D-pad    left stick -> analog stick
// The right stick, which the N64 has no place for, turns the race camera (src/main/bar_camera.cpp), and
// pressing it (R3) is 0x80, a bit of the N64's button word that its controller never sets. Its four directions
// can be buttons as well (Custom): stick_buttons below.
// Nintendo's N64 controller has the game's own buttons: A, B, Z, Start, L, R and C are themselves, and its ZR is
// 0x40, the other bit that is never set. libnx's pad does not know its style (NpadLagon), so read_n64 does.
//   Hold - and + together for 2 s for the port's menu (port_menu.cpp); on the N64 controller, Z or ZR and Start.
// settings.ini swap_ab=1 swaps A and B (by position instead of by label), not on the N64 controller.
// A Beetle Battle, whose buttons are fixed in the game, has gas and brake where Standard has them: battle_buttons.
// A profile with the gyro on (src/main/bar_gyro.h): tilting the controller moves the analog stick while driving (measure_tilt).
// Port 1 reads controller 1 *and* the handheld Joy-Cons, so handheld mode works.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <switch.h>

#include "main/bar_gyro.h"
#include "main/bar_rumble.hpp"

#include "platform.h"
#include "port_menu.h"

namespace {
    // N64 controller button bits (as BAR reads them; see src/game/input_config.cpp).
    constexpr uint16_t N64_A = 0x8000, N64_B = 0x4000, N64_Z = 0x2000, N64_START = 0x1000;
    constexpr uint16_t N64_DUP = 0x0800, N64_DDOWN = 0x0400, N64_DLEFT = 0x0200, N64_DRIGHT = 0x0100;
    constexpr uint16_t N64_L = 0x0020, N64_R = 0x0010;
    constexpr uint16_t SWITCH_R3 = 0x0080, N64_ZR = 0x0040;   // src/main/bar_controller.cpp has them too
    constexpr uint16_t N64_CUP = 0x0008, N64_CDOWN = 0x0004, N64_CLEFT = 0x0002, N64_CRIGHT = 0x0001;

    constexpr int kAnalogMax = 80;           // the N64 stick's usable range
    constexpr int kStickDeadzone = 1700;     // out of 32767 (2500 until 0.5.3)
    constexpr uint64_t kMenuHoldNs = 2000000000ull;
    // How long one button of the two for the menu waits for the other before the game gets it.
    constexpr uint64_t kComboWaitNs = 100000000ull;
    // A press reaches the game for at least this long. The game reads the controllers once per
    // frame of its own; when a frame takes longer than a quick tap, the tap fell between two reads
    // and was lost (console report of 2026-12-18: buttons "sometimes" worked while the game was
    // slow). 100 ms covers a game running down to about 10 frames per second.
    constexpr uint64_t kMinPressNs = 100000000ull;

    PadState g_pads[4];
    // bits 0-15 buttons, 16-23 stick x, 24-31 stick y, bit 32 connected, 40-47 and 48-55 right stick.
    std::atomic<uint64_t> g_state[4];
    std::atomic<bool> g_exit_requested{false};
    std::atomic<int> g_pad_kind[4];                 // 1 = the N64 controller; stays after it has gone
    std::atomic<bool> g_driving{false};
    std::atomic<bool> g_battle{false};
    std::atomic<uint16_t> g_battle_muted[4];        // held when a battle began or ended, and not let go since
    std::atomic<uint64_t> g_stick_buttons[4];       // the N64 button of each right stick direction, 16 bits each
    uint16_t g_muted[4] = {};                       // held when the menu closed, and not let go since
    // Main thread only: the buttons held at the previous poll and when each one went down.
    uint16_t g_prev_buttons[4] = {};
    uint64_t g_pressed_at[4][16] = {};

    // Keeps each button of a short press reported until kMinPressNs after it went down.
    uint64_t stretch_presses(int port, uint64_t state, uint64_t now) {
        const uint16_t held = (uint16_t)(state & 0xFFFF);
        uint16_t reported = held;
        for (int bit = 0; bit < 16; bit++) {
            const uint16_t mask = (uint16_t)(1u << bit);
            if (held & mask) {
                if (!(g_prev_buttons[port] & mask)) {
                    g_pressed_at[port][bit] = now;
                }
            } else if (g_pressed_at[port][bit] != 0 && now - g_pressed_at[port][bit] < kMinPressNs) {
                reported |= mask;
            }
        }
        g_prev_buttons[port] = held;
        return (state & ~0xFFFFull) | reported;
    }

    // ---- Steering by tilting ------------------------------------------------------------------------
    // The steering angle is how far the controller is turned from level, whichever way it is held:
    // the direction of gravity in the controller's own axes, followed with the gyro and held level by
    // the accelerometer, so it neither drifts nor picks up the shake of the hands. hid's axes: x to
    // the right, y to the top edge, z out of the face; `acceleration` points down at rest (z = -1 g
    // lying flat), so its x is positive with the right side down.
    struct Motion {
        HidSixAxisSensorHandle handle;
        u64 last_sample = 0;
        bool valid = false;
        float gx = 0.0f, gy = 0.0f, gz = 0.0f;
    };
    enum { kHandheld, kFullKey, kDualLeft, kDualRight, kSensors, kN64 = kSensors };    // kN64: vibration only
    struct TiltPort {
        bool started = false;
        Motion sensor[kSensors];
        uint64_t logged_at = 0;
    };
    TiltPort g_tilt[4];
    std::atomic<uint32_t> g_gyro[4];                // bar::Gyro, packed; 0 for a player without one
    std::atomic<bool> g_gyro_steers[4];
    std::atomic<uint64_t> g_gyro_wanted[4];         // the page that shows the tilt was drawn then
    std::atomic<int> g_gyro_degrees[4];             // in tenths; kNoTilt without a sensor
    constexpr int kNoTilt = 10000;

    void follow_gravity(Motion& m) {
        HidSixAxisSensorState states[16];
        const size_t count = hidGetSixAxisSensorStates(m.handle, states, 16);   // newest first
        if (count == 0) {
            m.valid = false;
            return;
        }
        if (states[0].sampling_number < m.last_sample) {
            m.last_sample = 0;   // reconnected
        }
        for (size_t i = count; i-- > 0;) {
            const HidSixAxisSensorState& s = states[i];
            if (s.sampling_number <= m.last_sample) {
                continue;
            }
            m.last_sample = s.sampling_number;
            const float ax = s.acceleration.x, ay = s.acceleration.y, az = s.acceleration.z;
            const float force = std::sqrt(ax * ax + ay * ay + az * az);   // in g
            if (force < 0.3f) {
                m.valid = false;   // no sensor (some third-party controllers), or falling
                continue;
            }
            if (!m.valid) {
                m.gx = ax / force; m.gy = ay / force; m.gz = az / force;
                m.valid = true;
                continue;
            }
            const float dt = s.delta_time > 500000 && s.delta_time < 50000000 ? (float)s.delta_time * 1e-9f : 0.005f;
            // A direction fixed in the room turns against the controller: dg/dt = g x w (w in turns/s).
            const float turn = 6.2831853f * dt;
            const float wx = s.angular_velocity.x * turn, wy = s.angular_velocity.y * turn, wz = s.angular_velocity.z * turn;
            float gx = m.gx + (m.gy * wz - m.gz * wy);
            float gy = m.gy + (m.gz * wx - m.gx * wz);
            float gz = m.gz + (m.gx * wy - m.gy * wx);
            // Pull towards the accelerometer over 0.3 s, less while it feels more than gravity.
            const float trust = std::max(0.0f, 1.0f - std::fabs(force - 1.0f) * 3.0f) * dt / 0.3f;
            gx += (ax / force - gx) * trust;
            gy += (ay / force - gy) * trust;
            gz += (az / force - gz) * trust;
            const float length = std::sqrt(gx * gx + gy * gy + gz * gz);
            if (length < 0.1f) {
                m.valid = false;
                continue;
            }
            m.gx = gx / length; m.gy = gy / length; m.gz = gz / length;
        }
    }

    // How far a port's controller is turned to the right, in degrees. False without a sensor.
    bool measure_tilt(int port, const PadState& pad, uint64_t now, float& degrees) {
        TiltPort& t = g_tilt[port];
        const HidNpadIdType id = (HidNpadIdType)(HidNpadIdType_No1 + port);
        if (!t.started) {
            t.started = true;
            if (port == 0) {
                hidGetSixAxisSensorHandles(&t.sensor[kHandheld].handle, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
                hidStartSixAxisSensor(t.sensor[kHandheld].handle);
            }
            hidGetSixAxisSensorHandles(&t.sensor[kFullKey].handle, 1, id, HidNpadStyleTag_NpadFullKey);
            hidStartSixAxisSensor(t.sensor[kFullKey].handle);
            HidSixAxisSensorHandle dual[2];
            hidGetSixAxisSensorHandles(dual, 2, id, HidNpadStyleTag_NpadJoyDual);
            for (int i = 0; i < 2; i++) {
                t.sensor[kDualLeft + i].handle = dual[i];
                hidStartSixAxisSensor(dual[i]);
            }
        }
        const u32 style = padGetStyleSet(&pad);
        int first = -1, last = -1;
        if (port == 0 && (style & HidNpadStyleTag_NpadHandheld)) {
            first = last = kHandheld;
        } else if (style & HidNpadStyleTag_NpadFullKey) {
            first = last = kFullKey;
        } else if (style & HidNpadStyleTag_NpadJoyDual) {
            first = kDualLeft;
            last = kDualRight;
        }
        float sum = 0.0f;
        int sensors = 0;
        for (int i = 0; i < kSensors; i++) {
            Motion& m = t.sensor[i];
            if (first < 0 || i < first || i > last) {
                m.valid = false;
                continue;
            }
            follow_gravity(m);
            if (m.valid) {
                sum += m.gx;
                sensors++;
            }
        }
        degrees = 0.0f;
        if (sensors != 0) {
            degrees = std::asin(std::clamp(sum / (float)sensors, -1.0f, 1.0f)) * 57.29578f;
        }
        if (now - t.logged_at >= 15000000000ull) {
            t.logged_at = now;
            const Motion& m = t.sensor[first < 0 ? 0 : first];
            std::printf("[bar-nx] gyro: port %d style %X, %d sensor(s), gravity %.2f %.2f %.2f, tilt %.1f deg\n",
                        port + 1, (unsigned)style, sensors, m.gx, m.gy, m.gz, degrees);
        }
        return sensors != 0;
    }

    void stop_tilt(int port) {
        for (Motion& m : g_tilt[port].sensor) {
            m.valid = false;
        }
    }

    // ---- The Rumble Pak -----------------------------------------------------------------------------
    // The game switches the pak's motor on and off many times a second, and how much of the time it is on
    // is how strong it feels. src/main/bar_rumble.cpp (the PC port's) keeps that motor: its speed, 0..1,
    // goes to the controller's vibration, both sides alike, at the low frequency of a turning weight.
    struct RumblePort {
        bool started = false;
        HidVibrationDeviceHandle handle[kN64 + 1][2];   // handheld, full controller, a Joy-Con pair, N64 (one motor)
        uint64_t test_until = 0;
        std::atomic<uint64_t> written_at{0};
        int device = -1;
        float amplitude = 0.0f;             // the N64 controller's motor: 1 on, 0 off
        u32 n64_type = 0;                   // hid's name for that motor
        float owed = 0.0f;                  // how long it should have been on and was not, in polls
        int polls = 0;                      // since it was switched
    };
    RumblePort g_rumble[4];
    std::atomic<bool> g_rumble_silent{false};

    // The N64 controller's state; libnx 4's padUpdate skips its style. Its buttons and stick are where the full
    // controller's are, as for the other retro controllers (hidGetNpadStatesLucia and ...Lager; inference for this one,
    // so the other list that has every controller is asked as well).
    struct N64Pad {
        bool connected = false;
        u64 buttons = 0;
        HidAnalogStickState stick{};
    };
    N64Pad g_n64[4];

    N64Pad read_n64(int port) {
        const HidNpadIdType id = (HidNpadIdType)(HidNpadIdType_No1 + port);
        N64Pad pad;
        if ((hidGetNpadStyleSet(id) & HidNpadStyleTag_NpadLagon) == 0) {
            return pad;
        }
        HidNpadFullKeyState state{};
        if (hidGetNpadStatesFullKey(id, &state, 1) != 0 && (state.attributes & HidNpadAttribute_IsConnected)) {
            return N64Pad{true, state.buttons, state.analog_stick_l};
        }
        HidNpadSystemExtState other{};
        if (hidGetNpadStatesSystemExt(id, &other, 1) != 0 && (other.attributes & HidNpadAttribute_IsConnected)) {
            return N64Pad{true, other.buttons, other.analog_stick_l};
        }
        return pad;
    }

    // Which controller a port has, and in bar.log each button the first time it is pressed on the N64 one.
    void follow_pad(int port, const PadState& pad) {
        const HidNpadIdType id = (HidNpadIdType)(HidNpadIdType_No1 + port);
        static u32 seen_style[4] = {}, seen_type[4] = {};
        static u64 seen_buttons[4] = {};
        g_n64[port] = read_n64(port);
        const u32 style = hidGetNpadStyleSet(id), type = hidGetNpadDeviceType(id);
        const bool n64 = g_n64[port].connected || (padIsConnected(&pad) && (type & HidDeviceTypeBits_Lagon) != 0);
        if (n64 || padIsConnected(&pad)) {
            g_pad_kind[port].store(n64 ? 1 : 0, std::memory_order_relaxed);
        }
        if (style != seen_style[port] || type != seen_type[port]) {
            seen_style[port] = style;
            seen_type[port] = type;
            std::printf("[bar-nx] controller %d: style %X, type %X%s\n", port + 1, (unsigned)style, (unsigned)type, n64 ? ", N64" : "");
        }
        if (n64) {
            const u64 held = g_n64[port].connected ? g_n64[port].buttons : padGetButtons(&pad);
            if ((held & ~seen_buttons[port]) != 0) {
                std::printf("[bar-nx] N64 controller %d: button %llX\n", port + 1, (unsigned long long)(held & ~seen_buttons[port]));
                seen_buttons[port] |= held;
            }
        }
    }

    bool connected(int port) { return g_n64[port].connected || padIsConnected(&g_pads[port]); }

    int rumble_device(int port, const PadState& pad) {
        if (g_n64[port].connected) return kN64;
        const u32 style = padGetStyleSet(&pad);
        if (port == 0 && (style & HidNpadStyleTag_NpadHandheld)) return kHandheld;
        if (style & HidNpadStyleTag_NpadFullKey) return kFullKey;
        if (style & HidNpadStyleTag_NpadJoyDual) return kDualLeft;
        return -1;
    }

    // The N64 controller has a motor that turns or does not, with a hid command of its own, SendVibrationValueInBool
    // (212, [11.0.0+]; libnx 4 has no function for it). hid takes amplitudes for it as well, and nothing happens: the
    // console report about 0.5.9.
    Result send_motor(HidVibrationDeviceHandle handle, bool on) {
        const struct { u8 on; u8 pad[3]; HidVibrationDeviceHandle handle; u64 user; } in = {on, {}, handle, appletGetAppletResourceUserId()};
        static_assert(sizeof(in) == 16);
        return serviceDispatchIn(hidGetServiceSession(), 212, in, .in_send_pid = true);
    }

    void switch_n64_motor(RumblePort& r, bool on) {
        static Result last = ~0u;
        const HidVibrationDeviceHandle handle = r.handle[kN64][0];
        const Result result = r.n64_type == HidVibrationDeviceType_GcErm
            ? hidSendVibrationGcErmCommand(handle, on ? HidVibrationGcErmCommand_Start : HidVibrationGcErmCommand_Stop) : send_motor(handle, on);
        if (result != last) {
            std::printf("[bar-nx] rumble: the N64 controller's motor %s: %X\n", on ? "on" : "off", (unsigned)result);
            last = result;
        }
        if (result != 0 || r.n64_type == HidVibrationDeviceType_LinearResonantActuator) {
            const HidVibrationValue value = {on ? 0.85f : 0.0f, 130.0f, on ? 0.2f : 0.0f, 260.0f};
            hidSendVibrationValues(&handle, &value, 1);
        }
    }

    // Whether that motor turns now, for a strength of 0..1: on for that share of the time, never shorter than two polls.
    bool n64_motor(RumblePort& r, float strength) {
        const bool on = r.amplitude != 0.0f;
        if (strength < 0.04f) {
            r.owed = 0.0f;
            return false;
        }
        r.owed = std::clamp(r.owed + strength - (on ? 1.0f : 0.0f), -3.0f, 3.0f);
        return ++r.polls < 2 ? on : r.owed > 0.0f;
    }

    void send_vibration(RumblePort& r, int device, float amplitude) {
        if (device == kN64) {
            switch_n64_motor(r, amplitude != 0.0f);
            return;
        }
        HidVibrationValue value[2];
        for (HidVibrationValue& v : value) {
            v.amp_low = amplitude;
            v.freq_low = 130.0f;
            v.amp_high = amplitude * 0.25f;
            v.freq_high = 260.0f;
        }
        hidSendVibrationValues(r.handle[device], value, 2);
    }

    void rumble_poll(uint64_t now) {
        static uint64_t last = 0;
        if (now - last < 15000000ull) {
            return;   // about 60 times a second; the main loop runs far more often
        }
        last = now;
        uint16_t strength[bar::rumble::kPorts];
        bool send[bar::rumble::kPorts];
        bar::rumble::step(100.0, g_rumble_silent.load(std::memory_order_relaxed) || bar::nx::port_menu_open(), strength, send);
        for (int port = 0; port < 4; port++) {
            RumblePort& r = g_rumble[port];
            const int device = connected(port) ? rumble_device(port, g_pads[port]) : -1;
            const float percent = (float)bar::nx::rumble_now(port) / 100.0f;
            // A motor left on by a game that no longer talks to it (a stop, a crash) does not go on for ever.
            const bool stale = now - r.written_at.load(std::memory_order_relaxed) > 1500000000ull;
            float amplitude = 0.0f;
            if (strength[port] != 0 && !stale) {
                // Half speed feels like more than half: the hand is about as linear as a square root.
                amplitude = 0.85f * std::pow((float)strength[port] / 65535.0f * percent, 0.6f);
            }
            if (now < r.test_until) {
                amplitude = 0.85f * std::pow(0.6f * percent, 0.6f);     // the menu's sample of the strength
            }
            if (device != r.device) {
                if (r.device >= 0 && r.amplitude != 0.0f) send_vibration(r, r.device, 0.0f);
                r.device = device;
                r.amplitude = 0.0f;
            }
            if (device < 0 || (device != kN64 && amplitude == r.amplitude && !send[port]) ||
                (device == kN64 && amplitude == 0.0f && r.amplitude == 0.0f)) {
                continue;
            }
            if (!r.started) {
                r.started = true;
                const HidNpadIdType id = (HidNpadIdType)(HidNpadIdType_No1 + port);
                hidInitializeVibrationDevices(r.handle[kHandheld], 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
                hidInitializeVibrationDevices(r.handle[kFullKey], 2, id, HidNpadStyleTag_NpadFullKey);
                hidInitializeVibrationDevices(r.handle[kDualLeft], 2, id, HidNpadStyleTag_NpadJoyDual);
                const Result n64 = hidInitializeVibrationDevices(r.handle[kN64], 1, id, HidNpadStyleTag_NpadLagon);
                HidVibrationDeviceInfo info{};
                const Result known = n64 == 0 ? hidGetVibrationDeviceInfo(r.handle[kN64][0], &info) : n64;
                r.n64_type = known == 0 ? info.type : 0;
                std::printf("[bar-nx] rumble: port %d started (N64 controller: %X, motor type %u, %X)\n", port + 1, (unsigned)n64,
                            (unsigned)info.type, (unsigned)known);
            }
            if (device == kN64) {
                const bool on = n64_motor(r, amplitude / 0.85f);
                if (on != (r.amplitude != 0.0f)) {
                    r.amplitude = on ? 1.0f : 0.0f;
                    r.polls = 0;
                    switch_n64_motor(r, on);
                }
                continue;
            }
            if (std::fabs(amplitude - r.amplitude) < 0.02f && (amplitude == 0.0f) == (r.amplitude == 0.0f) && !send[port]) {
                continue;
            }
            r.amplitude = amplitude;
            send_vibration(r, device, amplitude);
        }
    }

    int scale_axis(int value) {
        if (value > -kStickDeadzone && value < kStickDeadzone) {
            return 0;
        }
        int scaled = value * kAnalogMax / 32767;
        if (scaled > kAnalogMax) scaled = kAnalogMax;
        if (scaled < -kAnalogMax) scaled = -kAnalogMax;
        return scaled;
    }

    // -100..100, from the edge of a dead zone wide enough that a stick pushed sideways only turns the
    // camera sideways.
    int right_axis(int value) {
        constexpr int kDead = 5000;
        const int beyond = std::max(std::abs(value) - kDead, 0) * 100 / (31000 - kDead);
        return value < 0 ? -std::min(beyond, 100) : std::min(beyond, 100);
    }

    // The stick's x with what the tilt adds to it, or instead of it. The N64 controller has no sensors that are read.
    int with_gyro(int port, const PadState& pad, uint64_t now, int x) {
        const uint32_t packed = g_n64[port].connected ? 0 : g_gyro[port].load(std::memory_order_relaxed);
        const bool steers = packed != 0 && g_gyro_steers[port].load(std::memory_order_relaxed);
        const bool shown = packed != 0 && now - g_gyro_wanted[port].load(std::memory_order_relaxed) < 500000000ull;
        if (!steers && !shown) {
            stop_tilt(port);
            g_gyro_degrees[port].store(kNoTilt, std::memory_order_relaxed);
            return x;
        }
        float degrees = 0.0f;
        const bool there = measure_tilt(port, pad, now, degrees);
        g_gyro_degrees[port].store(there ? (int)std::lround(degrees * 10.0f) : kNoTilt, std::memory_order_relaxed);
        if (!steers || !there) return x;
        const bar::Gyro gyro = bar::Gyro::unpack(packed);
        return std::clamp((gyro.stick ? x : 0) + gyro.steer(degrees), -kAnalogMax, kAnalogMax);
    }

    uint64_t sample(int port, PadState& pad, uint64_t now) {
        if (!connected(port)) {
            return 0;
        }
        const N64Pad& n64 = g_n64[port];
        const u64 held = (padIsConnected(&pad) ? padGetButtons(&pad) : 0) | (n64.connected ? n64.buttons & ~HidNpadButton_ZR : 0);
        const bool swap_ab = bar::nx::settings().swap_ab != 0 && !n64.connected;
        uint16_t b = 0;
        if (held & HidNpadButton_A) b |= swap_ab ? N64_B : N64_A;
        if (held & HidNpadButton_B) b |= swap_ab ? N64_A : N64_B;
        if (held & HidNpadButton_ZL) b |= N64_Z;
        if (held & HidNpadButton_L) b |= N64_L;
        if (held & HidNpadButton_R) b |= N64_R;
        if (held & HidNpadButton_ZR) b |= N64_CRIGHT;
        if (held & HidNpadButton_Plus) b |= N64_START;
        if (held & HidNpadButton_Up) b |= N64_DUP;
        if (held & HidNpadButton_Down) b |= N64_DDOWN;
        if (held & HidNpadButton_Left) b |= N64_DLEFT;
        if (held & HidNpadButton_Right) b |= N64_DRIGHT;
        if (held & HidNpadButton_X) b |= N64_CUP;
        if (held & HidNpadButton_Y) b |= N64_CLEFT;
        if (held & HidNpadButton_Minus) b |= N64_CDOWN;
        if (held & HidNpadButton_StickR) b |= SWITCH_R3;
        if (n64.connected) {
            if (n64.buttons & HidNpadButton_ZR) b |= N64_ZR;
            if (n64.buttons & HidNpadButton_LagonCUp) b |= N64_CUP;
            if (n64.buttons & HidNpadButton_LagonCDown) b |= N64_CDOWN;
            if (n64.buttons & HidNpadButton_LagonCLeft) b |= N64_CLEFT;
            if (n64.buttons & HidNpadButton_LagonCRight) b |= N64_CRIGHT;
        }

        const HidAnalogStickState left = n64.connected ? n64.stick : padGetStickPos(&pad, 0);
        int x = scale_axis(left.x);
        x = with_gyro(port, pad, now, x);
        const int y = scale_axis(left.y);   // libnx and the N64 both report up as positive
        const HidAnalogStickState right = n64.connected ? HidAnalogStickState{} : padGetStickPos(&pad, 1);
        const int rx = right_axis(right.x), ry = right_axis(right.y);
        return (uint64_t)b
             | ((uint64_t)(uint8_t)(int8_t)x << 16)
             | ((uint64_t)(uint8_t)(int8_t)y << 24)
             | (1ull << 32)
             | ((uint64_t)(uint8_t)(int8_t)rx << 40)
             | ((uint64_t)(uint8_t)(int8_t)ry << 48);
    }

    // The right stick's directions that count as pressed: bits up, down, left, right.
    unsigned directions(uint64_t state) {
        constexpr int kPressed = 50;
        const int x = (int8_t)(uint8_t)(state >> 40), y = (int8_t)(uint8_t)(state >> 48);
        return (y > kPressed ? 1u : 0u) | (y < -kPressed ? 2u : 0u) | (x < -kPressed ? 4u : 0u) | (x > kPressed ? 8u : 0u);
    }

    // While driving, the buttons that stand for the right stick (Custom). The same button pressed itself does nothing:
    // no action has it, and it was only free to be used here for that reason.
    uint64_t stick_buttons(int port, uint64_t state) {
        const uint64_t buttons = g_stick_buttons[port].load(std::memory_order_relaxed);
        if (buttons == 0 || !g_driving.load(std::memory_order_relaxed)) {
            return state;
        }
        const unsigned held = directions(state);
        for (int d = 0; d < 4; d++) {
            const uint16_t button = (uint16_t)(buttons >> (d * 16));
            state &= ~(uint64_t)button;
            if (held & (1u << d)) state |= button;
        }
        return state;
    }

    // ---- Beetle Battle -----------------------------------------------------------------------------------
    // The game does not look at the player's pattern there (func_plyr_00401484 in state 6, func_battle_004049C8): A is
    // gas, B brake, C-down hand brake, Z reverse, R the weapon, C-right the horn. The N64 controller keeps that; on the
    // others ZR is gas and ZL brake, as in Standard, with the hand brake and the horn from there too (A, L and R),
    // Y is reverse and B the weapon.
    uint16_t battle_buttons(uint16_t held) {
        constexpr struct { uint16_t from, to; } kMoves[] = {{N64_CRIGHT, N64_A}, {N64_Z, N64_B}, {N64_CLEFT, N64_Z}, {N64_B, N64_R},
                                                            {N64_A, N64_CDOWN}, {N64_L, N64_CRIGHT}, {N64_R, N64_CRIGHT}};
        uint16_t out = held & (N64_START | N64_DUP | N64_DDOWN | N64_DLEFT | N64_DRIGHT | N64_CUP | SWITCH_R3);
        for (const auto& move : kMoves) {
            if (held & move.from) out |= move.to;
        }
        return out;
    }

    // ---- The two buttons for the port's menu ----------------------------------------------------------
    // - does something in a race and + pauses it, so pressed together the game gets neither: each waits a tenth of
    // a second for the other, and a shorter press goes out when it ends. Z on the N64 controller is never held back,
    // it shifts gears.
    struct Combo {
        struct Button { uint64_t since = 0; bool held = false, sent = false, with_other = false; } start, other;
        uint64_t both_since = 0;
        bool opened = false;
    };
    Combo g_combo[4];

    uint64_t combo_button(Combo::Button& button, bool held, bool both, uint64_t mask, uint64_t now) {
        uint64_t out = 0;
        if (held && !button.held) {
            button = Combo::Button{};
            button.since = now;
        }
        button.with_other |= held && both;
        if (held) {
            if (button.sent || (!button.with_other && now - button.since >= kComboWaitNs)) {
                button.sent = true;
                out = mask;
            }
        } else if (button.held && !button.sent && !button.with_other) {
            out = mask;         // stretch_presses makes it last
        }
        button.held = held;
        return out;
    }

    uint64_t menu_combo(int port, uint64_t state, uint64_t now, bool& open) {
        Combo& c = g_combo[port];
        const bool n64 = g_pad_kind[port].load(std::memory_order_relaxed) != 0;
        const uint64_t other = n64 ? N64_Z | N64_ZR : N64_CDOWN;
        const bool start_held = (state & N64_START) != 0, other_held = (state & other) != 0, both = start_held && other_held;
        if (!both) {
            c.both_since = 0;
            c.opened = false;
        } else if (c.both_since == 0) {
            c.both_since = now;
        } else if (!c.opened && now - c.both_since >= kMenuHoldNs) {
            c.opened = true;
            open = true;
        }
        uint64_t out = state & ~(uint64_t)N64_START;
        out |= combo_button(c.start, start_held, both, N64_START, now);
        if (!n64) {
            out = (out & ~other) | combo_button(c.other, other_held, both, other, now);
        }
        return out;
    }

    std::atomic<unsigned> g_controllers{0}, g_rumble_try{0};

    // What the menu understands, from every controller together.
    unsigned menu_keys(uint64_t state) {
        const int x = (int8_t)(uint8_t)(state >> 16), y = (int8_t)(uint8_t)(state >> 24);
        unsigned keys = 0;
        if ((state & N64_DUP) || y > 45) keys |= bar::nx::kMenuUp;
        if ((state & N64_DDOWN) || y < -45) keys |= bar::nx::kMenuDown;
        if ((state & N64_DLEFT) || x < -45) keys |= bar::nx::kMenuLeft;
        if ((state & N64_DRIGHT) || x > 45) keys |= bar::nx::kMenuRight;
        if (state & N64_A) keys |= bar::nx::kMenuAccept;
        if (state & (N64_B | N64_START)) keys |= bar::nx::kMenuBack;
        return keys;
    }
}

void bar::nx::input_init() {
    // Without its style in the list, the system shows the N64 controller as a full one, C buttons and all missing.
    padConfigureInput(4, HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadLagon);
    // Port 1: controller 1 or the Joy-Cons attached to the console (handheld mode).
    padInitializeDefault(&g_pads[0]);
    padInitialize(&g_pads[1], HidNpadIdType_No2);
    padInitialize(&g_pads[2], HidNpadIdType_No3);
    padInitialize(&g_pads[3], HidNpadIdType_No4);
    for (auto& state : g_state) {
        state.store(0, std::memory_order_relaxed);
    }
}

void bar::nx::input_poll() {
    const uint64_t now = armTicksToNs(armGetSystemTick());
    const bool was_open = bar::nx::port_menu_open();
    bool open = false;
    unsigned keys = 0;
    uint64_t states[4];
    for (int i = 0; i < 4; i++) {
        padUpdate(&g_pads[i]);
        follow_pad(i, g_pads[i]);
        const uint64_t state = sample(i, g_pads[i], now);
        keys |= menu_keys(state);
        states[i] = menu_combo(i, stick_buttons(i, state), now, open);
    }
    unsigned players = 0;
    for (int i = 0; i < 4; i++) players |= connected(i) ? 1u << i : 0u;
    g_controllers.store(players, std::memory_order_relaxed);
    const unsigned tries = g_rumble_try.exchange(0);
    for (int i = 0; i < 4; i++) {
        if (tries & (1u << i)) bar::nx::rumble_test(i);
    }
    if (was_open) {
        bar::nx::port_menu_keys(keys, now);
    } else if (open) {
        bar::nx::port_menu_show(players, keys, now);
    }
    bar::nx::port_menu_tick();
    const bool is_open = bar::nx::port_menu_open();
    for (int i = 0; i < 4; i++) {
        // The game gets nothing while the menu is there, nor what was still held when it closed.
        g_muted[i] = is_open ? 0xFFFF : g_muted[i] & (uint16_t)states[i];
        const uint64_t state = is_open ? states[i] & (1ull << 32) : states[i] & ~(uint64_t)g_muted[i];
        g_state[i].store(is_open ? state : stretch_presses(i, state, now), std::memory_order_relaxed);
    }
    rumble_poll(now);
}

// port_menu.cpp, main thread: a third of a second of vibration at the player's strength.
void bar::nx::rumble_test(int port) {
    g_rumble[port].test_until = armTicksToNs(armGetSystemTick()) + 350000000ull;
}

void bar::nx::input_request_exit() {
    g_exit_requested.store(true);
}

// The game's thread: a motor switched on or off (src/main/os_unimpl_stubs.cpp).
extern "C" void bar_pak_motor(int port, bool on) {
    if (port >= 0 && port < 4) {
        g_rumble[port].written_at.store(armTicksToNs(armGetSystemTick()), std::memory_order_relaxed);
        bar::rumble::motor(port, on);
    }
}

// Rumble in the pause menu's Options (src/main/bar_menus.cpp), on the game's thread: which players have a controller, and a
// strength, tried at once.
extern "C" unsigned bar_nx_controllers() {
    return g_controllers.load(std::memory_order_relaxed);
}
extern "C" int bar_nx_rumble(int port) {
    return bar::nx::rumble_now(port & 3);
}
extern "C" void bar_nx_set_rumble(int port, int percent) {
    bar::nx::set_rumble(port & 3, percent);
    g_rumble_try.fetch_or(1u << (port & 3));
}

// In the HOME menu, and before the program ends.
void bar::nx::rumble_silence(bool silent) {
    g_rumble_silent.store(silent, std::memory_order_relaxed);
    if (silent) {
        for (RumblePort& r : g_rumble) {
            if (r.device >= 0 && r.amplitude != 0.0f) {
                r.amplitude = 0.0f;
                send_vibration(r, r.device, 0.0f);
            }
        }
    }
}

// src/main/bar_controller.cpp, at every controller read of the game.
extern "C" void bar_nx_set_gyro(int port, uint32_t gyro, int steers) {
    if (port < 0 || port >= 4) return;
    g_gyro[port].store(gyro, std::memory_order_relaxed);
    g_gyro_steers[port].store(steers != 0, std::memory_order_relaxed);
}

// src/main/bar_menus.cpp, each time it draws the gyro's page: the tilt in tenths of a degree, 10000 without a sensor.
extern "C" int bar_nx_tilt(int port) {
    if (port < 0 || port >= 4) return kNoTilt;
    g_gyro_wanted[port].store(armTicksToNs(armGetSystemTick()), std::memory_order_relaxed);
    return g_gyro_degrees[port].load(std::memory_order_relaxed);
}

// The same file: which controller a port has, and the right stick as buttons.
extern "C" int bar_nx_pad_kind(int port) {
    return port >= 0 && port < 4 ? g_pad_kind[port].load(std::memory_order_relaxed) : 0;
}

extern "C" unsigned bar_nx_right_stick_directions(int port) {
    return port >= 0 && port < 4 ? directions(g_state[port].load(std::memory_order_relaxed)) : 0;
}

extern "C" void bar_nx_set_stick_buttons(int port, const uint16_t buttons[4]) {
    uint64_t packed = 0;
    for (int d = 0; d < 4; d++) packed |= (uint64_t)buttons[d] << (d * 16);
    if (port >= 0 && port < 4) g_stick_buttons[port].store(packed, std::memory_order_relaxed);
}

extern "C" void bar_nx_set_driving(int driving) {
    g_driving.store(driving != 0, std::memory_order_relaxed);
}

// src/main/os_unimpl_stubs.cpp, before every controller read of the game: cars are being driven in a Beetle Battle. A
// button held at that moment would be pressed anew as another: none is after a battle (A goes on in the menu behind it),
// and before one it is not A or B, which left the menu.
extern "C" void bar_nx_set_battle(int battle) {
    if (g_battle.exchange(battle != 0, std::memory_order_relaxed) == (battle != 0)) {
        return;
    }
    for (int port = 0; port < 4; port++) {
        const uint16_t held = (uint16_t)g_state[port].load(std::memory_order_relaxed);
        g_battle_muted[port].store(battle != 0 ? held & (N64_A | N64_B) : held, std::memory_order_relaxed);
    }
}

// src/main/bar_camera.cpp, on the game's thread. An axis with a button on it does not turn the camera.
extern "C" void bar_nx_right_stick(int port, float* x, float* y) {
    const bool known = port >= 0 && port < 4;
    const uint64_t state = known ? g_state[port].load(std::memory_order_relaxed) : 0;
    const uint64_t buttons = known ? g_stick_buttons[port].load(std::memory_order_relaxed) : 0;
    *x = (buttons >> 32) != 0 ? 0.0f : (float)(int8_t)(uint8_t)(state >> 40) / 100.0f;
    *y = (uint32_t)buttons != 0 ? 0.0f : (float)(int8_t)(uint8_t)(state >> 48) / 100.0f;
}

bool bar::nx::input_exit_requested() {
    return g_exit_requested.load();
}

bool bar::nx::input_port_connected(int port) {
    if (port == 0) {
        // Player 1 is always plugged in, so the game never stalls on a "no controller" screen
        // while the Joy-Cons reconnect.
        return true;
    }
    if (port < 0 || port >= 4) {
        return false;
    }
    return (g_state[port].load(std::memory_order_relaxed) >> 32) != 0;
}

uint16_t bar::nx::input_buttons(int port) {
    if (port < 0 || port >= 4) {
        return 0;
    }
    uint16_t held = (uint16_t)(g_state[port].load(std::memory_order_relaxed) & 0xFFFF);
    if (g_pad_kind[port].load(std::memory_order_relaxed) == 0) {
        held &= ~(g_battle_muted[port].fetch_and(held, std::memory_order_relaxed) & held);
        if (g_battle.load(std::memory_order_relaxed)) held = battle_buttons(held);
    }
    return held;
}

void bar::nx::input_stick(int port, int8_t* x, int8_t* y) {
    uint64_t state = (port >= 0 && port < 4) ? g_state[port].load(std::memory_order_relaxed) : 0;
    if (x != nullptr) *x = (int8_t)(uint8_t)(state >> 16);
    if (y != nullptr) *y = (int8_t)(uint8_t)(state >> 24);
}
