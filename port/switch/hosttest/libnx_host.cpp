// hosttest/libnx_host.cpp - Linux stand-ins for the libnx calls of port/switch/platform/.
//
// The controllers' buttons come from a script in BAR_HOSTTEST_INPUT:
//   "[<port>@]<start s>:<duration s>:<BUTTON[+BUTTON...]>[:<left x>:<left y>[:<right x>:<right y>]],..."
// e.g. "8:0.2:PLUS,11:0.2:A,14:30:A:0:0" presses + at 8 s, A at 11 s, then holds A for 30 s; "2@20:1:A" is
// controller 2. Button names: A B X Y L R ZL ZR PLUS MINUS R3 UP DOWN LEFT RIGHT CLEFT CUP CRIGHT CDOWN. Stick
// values are -32767..32767. BAR_HOSTTEST_PADS says which controllers there are, one letter for each port:
// H handheld (port 1), P Pro Controller, N the N64 one, - none; unset, H.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include <switch.h>

#include "sysclk_client.h"

namespace {
    const auto g_start = std::chrono::steady_clock::now();

    double seconds_since_start() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    }

    struct Step {
        int port;
        double start;
        double duration;
        u64 buttons;
        s32 lx;
        s32 ly;
        s32 rx;
        s32 ry;
    };

    u64 button_bit(const std::string& name) {
        static const struct { const char* name; u64 bit; } names[] = {
            {"A", HidNpadButton_A}, {"B", HidNpadButton_B}, {"X", HidNpadButton_X}, {"Y", HidNpadButton_Y},
            {"L", HidNpadButton_L}, {"R", HidNpadButton_R}, {"ZL", HidNpadButton_ZL}, {"ZR", HidNpadButton_ZR},
            {"PLUS", HidNpadButton_Plus}, {"MINUS", HidNpadButton_Minus}, {"R3", HidNpadButton_StickR}, {"UP", HidNpadButton_Up},
            {"DOWN", HidNpadButton_Down}, {"LEFT", HidNpadButton_Left}, {"RIGHT", HidNpadButton_Right},
            {"CLEFT", HidNpadButton_LagonCLeft}, {"CUP", HidNpadButton_LagonCUp}, {"CRIGHT", HidNpadButton_LagonCRight},
            {"CDOWN", HidNpadButton_LagonCDown},
        };
        for (const auto& entry : names) {
            if (name == entry.name) {
                return entry.bit;
            }
        }
        if (!name.empty() && name != "NONE") {
            std::fprintf(stderr, "[hosttest] unknown button '%s' in BAR_HOSTTEST_INPUT\n", name.c_str());
        }
        return 0;
    }

    std::vector<std::string> split(const std::string& s, char sep) {
        std::vector<std::string> parts;
        size_t begin = 0;
        while (true) {
            const size_t end = s.find(sep, begin);
            parts.push_back(s.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
            if (end == std::string::npos) {
                return parts;
            }
            begin = end + 1;
        }
    }

    const std::vector<Step>& script() {
        static const std::vector<Step> steps = [] {
            std::vector<Step> parsed;
            const char* env = std::getenv("BAR_HOSTTEST_INPUT");
            if (env == nullptr || *env == '\0') {
                return parsed;
            }
            for (std::string item : split(env, ',')) {
                int port = 0;
                if (item.size() > 2 && item[1] == '@') {
                    port = item[0] - '1';
                    item.erase(0, 2);
                }
                const std::vector<std::string> fields = split(item, ':');
                if (fields.size() < 3) {
                    continue;
                }
                Step step{port, std::atof(fields[0].c_str()), std::atof(fields[1].c_str()), 0, 0, 0, 0, 0};
                for (const std::string& name : split(fields[2], '+')) {
                    step.buttons |= button_bit(name);
                }
                if (fields.size() >= 5) {
                    step.lx = std::atoi(fields[3].c_str());
                    step.ly = std::atoi(fields[4].c_str());
                }
                if (fields.size() >= 7) {
                    step.rx = std::atoi(fields[5].c_str());
                    step.ry = std::atoi(fields[6].c_str());
                }
                parsed.push_back(step);
            }
            std::fprintf(stderr, "[hosttest] %zu scripted input steps\n", parsed.size());
            return parsed;
        }();
        return steps;
    }
}

// BAR_HOSTTEST_ROUTE="<page>:<BUTTON[+BUTTON...]>[*<times>],...": walks the menus by what they show instead of by the
// clock. Each step waits until the game has been on that page for a moment, then controller 1 (all of them for A)
// presses the button for 0.25 s, up to as many times as it says (A 9 times, others once), and the next step comes when
// the page changes, or when the game is already on the page of a later one. NONE only waits. A page is the number in hex that the selection module keeps for its title; a number
// above FFF is the offset of the screen it runs (1F770 title, 1F808 main menu, 1F904 options); s<n> is a state of the
// game (s2 the demo, s5 a race). bar.log has the changes as "[hosttest] page" and "[hosttest] screen".
extern "C" int32_t* section_addresses;
extern "C" void bar_hosttest_picture(int number, bool last);     // sdl_egl.cpp
namespace {
    uint8_t* g_rdram = nullptr;
    int read_word(uint32_t address) {
        return g_rdram != nullptr && address >= 0x80000000u && address < 0x88000000u ? *(int32_t*)(g_rdram + (address & 0x1FFFFFFF)) : -1;
    }
    // BAR_HOSTTEST_KEYS="<KEY>[*<seconds held>][~<seconds after>] ...": pressed one after the other once the route is
    // through (and BAR_HOSTTEST_KEYS_AT seconds have gone by), "." for none.
    // A picture of each result (not with a "-" before the key), key_<nn>.ppm, goes
    // to BAR_HOSTTEST_FRAMES, and after the last one the run ends.
    u64 timed_keys(double now) {
        struct Key { u64 buttons; double hold, after; bool picture; };
        static const std::vector<Key> keys = [] {
            std::vector<Key> parsed;
            const char* env = std::getenv("BAR_HOSTTEST_KEYS");
            for (std::string item : split(env != nullptr ? env : "", ' ')) {
                if (item.empty()) continue;
                const bool picture = item[0] != '-';
                if (!picture) item.erase(0, 1);
                const std::vector<std::string> wait = split(item, '~'), hold = split(wait[0], '*');
                Key key{0, hold.size() > 1 ? std::atof(hold[1].c_str()) : 0.2, wait.size() > 1 ? std::atof(wait[1].c_str()) : 0.8, picture};
                if (hold[0] != ".") for (const std::string& name : split(hold[0], '+')) key.buttons |= button_bit(name);
                parsed.push_back(key);
            }
            return parsed;
        }();
        static const char* const at = std::getenv("BAR_HOSTTEST_KEYS_AT");
        static size_t i = 0;
        static double since = -1.0;
        if (i >= keys.size() || (at != nullptr && now < std::atof(at))) return 0;
        if (since < 0.0) since = now;
        if (now - since >= keys[i].hold + keys[i].after) {
            if (keys[i].picture || i + 1 == keys.size()) bar_hosttest_picture((int)i, i + 1 == keys.size());
            since = now;
            if (++i >= keys.size()) return 0;
        }
        return now - since < keys[i].hold ? keys[i].buttons : 0;
    }
    u64 route_buttons(double now) {
        struct Stop { bool state; int page; u64 buttons; int times; bool pressed = false; };
        static std::vector<Stop> stops = [] {
            std::vector<Stop> parsed;
            const char* env = std::getenv("BAR_HOSTTEST_ROUTE");
            for (const std::string& item : split(env != nullptr ? env : "", ',')) {
                const std::vector<std::string> f = split(item, ':');
                if (f.size() != 2 || f[0].empty()) continue;
                const std::vector<std::string> b = split(f[1], '*');
                Stop stop{f[0][0] == 's', (int)std::strtol(f[0].c_str() + (f[0][0] == 's'), nullptr, f[0][0] == 's' ? 10 : 16), 0,
                          b.size() > 1 ? std::atoi(b[1].c_str()) : b[0] == "A" ? 9 : 1};
                for (const std::string& name : split(b[0], '+')) stop.buttons |= button_bit(name);
                parsed.push_back(stop);
            }
            return parsed;
        }();
        static int page = -1, state = -1;
        static double page_since = 0, state_since = 0, press_until = 0, next = 0;
        const int base = g_rdram != nullptr ? section_addresses[167] : 0, item = read_word((uint32_t)base + 0x21D1C) - base;
        static int item_before = 0;
        static double item_since = 0;
        if (item != item_before) {
            item_since = now;
            item_before = item;
            std::fprintf(stderr, "[hosttest] screen %X (%.1f s)\n", item, now);
        }
        const int page_now = read_word((uint32_t)base + 0x21CE4), state_now = read_word(0x80025CF0 + 0xA4);
        if (page_now != page || state_now != state) {
            if (page_now != page) page_since = now;
            if (state_now != state) state_since = now;
            page = page_now;
            state = state_now;
            std::fprintf(stderr, "[hosttest] page %X, state %d (%.1f s)\n", page, state, now);
        }
        if (stops.empty()) return timed_keys(now);
        static u64 held = 0;
        if (now < press_until) return held;
        held = 0;
        if (stops.front().pressed && (stops.front().state ? state : stops.front().page > 0xFFF ? item : page) != stops.front().page) {
            stops.erase(stops.begin());
            if (stops.empty()) return 0;
        }
        const auto there = [&](const Stop& s) {
            return s.state ? state == s.page && now - state_since > 0.7 : s.page > 0xFFF ? state == 14 && item == s.page && now - item_since > 1.3
                                                                                      : state == 14 && page == s.page && now - page_since > 0.7;
        };
        // The game went past some of them (the demo comes or not, by how fast the machine is).
        for (size_t i = 1; i < stops.size() && !there(stops.front()); i++) {
            if (there(stops[i])) stops.erase(stops.begin(), stops.begin() + (long)i);
        }
        Stop& stop = stops.front();
        if (now >= next && there(stop)) {
            held = stop.buttons;
            stop.pressed = true;
            press_until = now + 0.25;
            next = now + (stop.times > 1 ? 1.5 : 0.8);
            if (--stop.times <= 0) stops.erase(stops.begin());
        }
        return held;
    }
}

// BAR_HOSTTEST_POKE="seconds:address:bytes:value,...": writes a value (address and value in hex, 1, 2 or 4 bytes)
// into the game's memory once, on the graphics thread, that many seconds into the run. 0 bytes prints memory
// instead, as many words as the value says.
extern "C" void bar_nx_set_resolution(int factor);

extern "C" void bar_hosttest_poke(uint8_t* rdram) {
    g_rdram = rdram;
    // BAR_HOSTTEST_RESOLUTION="seconds:factor": the resolution changes then, as from the game's Options.
    static const char* resolution = std::getenv("BAR_HOSTTEST_RESOLUTION");
    if (resolution != nullptr && seconds_since_start() >= std::atof(resolution)) {
        const char* const factor = std::strchr(resolution, ':');
        if (factor != nullptr) bar_nx_set_resolution(std::atoi(factor + 1));
        resolution = nullptr;
    }
    struct Poke { double at; uint32_t address; int bytes; uint32_t value; };
    static std::vector<Poke> pokes = [] {
        std::vector<Poke> parsed;
        const char* env = std::getenv("BAR_HOSTTEST_POKE");
        for (const std::string& item : split(env != nullptr ? env : "", ',')) {
            const std::vector<std::string> f = split(item, ':');
            if (f.size() == 4) {
                parsed.push_back({std::atof(f[0].c_str()), (uint32_t)std::strtoul(f[1].c_str(), nullptr, 16),
                                  std::atoi(f[2].c_str()), (uint32_t)std::strtoul(f[3].c_str(), nullptr, 16)});
            }
        }
        return parsed;
    }();
    for (size_t i = 0; i < pokes.size(); i++) {
        const Poke p = pokes[i];
        if (seconds_since_start() < p.at) {
            continue;
        }
        uint8_t* const base = rdram + (p.address & 0x1FFFFFFF);
        if (p.bytes == 0) {
            for (uint32_t w = 0; w < p.value; w++) {
                std::fprintf(stderr, (w % 8) == 0 ? "\n[hosttest] %08X: %08X" : "%.0s %08X", p.address + w * 4,
                             ((uint32_t*)base)[w]);
            }
            std::fprintf(stderr, "\n");
        } else if (p.bytes == 4) {
            *(uint32_t*)base = p.value;
        } else {
            for (int b = 0; b < p.bytes; b++) {     // the runtime keeps words in host order
                rdram[((p.address & 0x1FFFFFFF) + b) ^ 3] = (uint8_t)(p.value >> (8 * (p.bytes - 1 - b)));
            }
        }
        std::fprintf(stderr, "[hosttest] poke %08X = %X\n", p.address, p.value);
        pokes.erase(pokes.begin() + i--);
    }
}

// What BAR_HOSTTEST_CLOCKS describes (below).
namespace {
    struct ConsoleClocks {
        bool on = false, docked = false, sysclk = false;
        double hz[2] = {1020e6, 384e6}, need[2] = {0, 0};
        std::vector<std::pair<double, std::string>> events;
    };
    ConsoleClocks& console_clocks() {
        static ConsoleClocks c = [] {
            ConsoleClocks made;
            const char* const text = std::getenv("BAR_HOSTTEST_CLOCKS");
            if (text == nullptr) return made;
            std::istringstream in(text);
            std::string part;
            std::getline(in, part, ';');
            made.on = std::sscanf(part.c_str(), "%lf,%lf", &made.need[0], &made.need[1]) == 2;
            while (std::getline(in, part, ';')) {
                const size_t at = part.find('@');
                if (at != std::string::npos) made.events.emplace_back(std::atof(part.c_str() + at + 1), part.substr(0, at));
            }
            return made;
        }();
        while (!c.events.empty() && seconds_since_start() >= c.events.front().first) {
            const std::string what = c.events.front().second;
            c.events.erase(c.events.begin());
            std::printf("[hosttest] clocks: %s\n", what.c_str());
            if (what == "dock" || what == "undock") {
                c.docked = what == "dock";
                c.hz[0] = 1020e6;
                c.hz[1] = c.docked ? 768e6 : 384e6;
            } else if (what == "sysclk" || what == "nosysclk") {
                c.sysclk = what == "sysclk";
                if (c.sysclk) c.hz[1] = 307.2e6;
            } else if (what == "reset") {
                c.hz[0] = 1020e6;
                c.hz[1] = 384e6;
            } else if (what.compare(0, 4, "cpu=") == 0 || what.compare(0, 4, "gpu=") == 0) {
                c.need[what[0] == 'g'] = std::atof(what.c_str() + 4);
            }
        }
        return c;
    }
}
void bar::nx::sysclk_connect() {}
bar::nx::SysClk bar::nx::sysclk_ask() { return {false, console_clocks().sysclk}; }

extern "C" {

u64 armGetSystemTick(void) {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

AppletType appletGetAppletType(void) { return AppletType_Application; }
void appletHook(AppletHookCookie* cookie, AppletHookFn callback, void* param) {
    cookie->next = nullptr;
    cookie->callback = callback;
    cookie->param = param;
}
AppletFocusState appletGetFocusState(void) { return AppletFocusState_InFocus; }
AppletOperationMode appletGetOperationMode(void) { return console_clocks().docked ? AppletOperationMode_Console : AppletOperationMode_Handheld; }

Result socketInitializeDefault(void) { return 0; }
void socketExit(void) {}
int nxlinkStdio(void) { return -1; }

void svcExitProcess(void) {
    std::fprintf(stderr, "[hosttest] svcExitProcess after %.1f s\n", seconds_since_start());
    std::fflush(nullptr);
    _exit(0);
}

Result errorApplicationCreate(ErrorApplicationConfig* c, const char* dialog_message, const char*) {
    std::snprintf(c->message, sizeof(c->message), "%s", dialog_message != nullptr ? dialog_message : "");
    return 0;
}

Result errorApplicationShow(ErrorApplicationConfig* c) {
    std::fprintf(stderr, "[hosttest] ERROR DIALOG: %s\n", c->message);
    return 0;
}

void padConfigureInput(u32, u32) {}

void padInitializeDefault(PadState* pad) {
    std::memset(pad, 0, sizeof(*pad));
    pad->id = 0;
}

void padInitializeAny(PadState* pad) { padInitializeDefault(pad); }

void padInitialize(PadState* pad, HidNpadIdType id) {
    std::memset(pad, 0, sizeof(*pad));
    pad->id = static_cast<int>(id);
}

static void pad_update(PadState* pad) {
    static const char* const pads = std::getenv("BAR_HOSTTEST_PADS");
    const char* const kinds = pads != nullptr ? pads : "H";
    const char kind = pad->id < (int)std::strlen(kinds) ? kinds[pad->id] : '-';
    pad->style = kind == 'H' ? HidNpadStyleTag_NpadHandheld : kind == 'P' ? HidNpadStyleTag_NpadFullKey
               : kind == 'N' ? HidNpadStyleTag_NpadLagon : 0;
    pad->connected = pad->style != 0;
    pad->buttons = 0;
    pad->sticks[0] = HidAnalogStickState{0, 0};
    pad->sticks[1] = HidAnalogStickState{0, 0};
    if (!pad->connected) {
        return;
    }
    const double now = seconds_since_start();
    static u64 route = 0;
    if (pad->id == 0) route = route_buttons(now);
    pad->buttons |= pad->id == 0 ? route : route & HidNpadButton_A;     // every player accepts
    for (const Step& step : script()) {
        if (step.port == pad->id && now >= step.start && now < step.start + step.duration) {
            pad->buttons |= step.buttons;
            if (step.lx != 0 || step.ly != 0) {
                pad->sticks[0] = HidAnalogStickState{step.lx, step.ly};
            }
            if (step.rx != 0 || step.ry != 0) {
                pad->sticks[1] = HidAnalogStickState{step.rx, step.ry};
            }
        }
    }
}

// As on the console, padUpdate does not know the N64 controller: hidGetNpadStatesFullKey has it.
static HidNpadFullKeyState g_n64_state[4];
static u32 g_style[4];
bool padIsConnected(const PadState* pad) { return pad->connected; }
u32 hidGetNpadStyleSet(HidNpadIdType id) { return id < 4 ? g_style[id] : 0; }
u32 hidGetNpadDeviceType(HidNpadIdType id) { return id < 4 && g_style[id] == HidNpadStyleTag_NpadLagon ? HidDeviceTypeBits_Lagon : 0; }
size_t hidGetNpadStatesFullKey(HidNpadIdType id, HidNpadFullKeyState* states, size_t count) {
    if (id >= 4 || count == 0) return 0;
    states[0] = g_n64_state[id];
    return 1;
}
size_t hidGetNpadStatesSystemExt(HidNpadIdType, HidNpadSystemExtState*, size_t) { return 0; }
void padUpdate(PadState* pad) {
    pad_update(pad);
    const int id = pad->id;
    g_style[id] = pad->style == HidNpadStyleTag_NpadHandheld ? 0 : pad->style;
    g_n64_state[id] = HidNpadFullKeyState{};
    if (pad->style == HidNpadStyleTag_NpadLagon) {
        g_n64_state[id].buttons = pad->buttons;
        g_n64_state[id].analog_stick_l = pad->sticks[0];
        g_n64_state[id].attributes = HidNpadAttribute_IsConnected;
        *pad = PadState{};
        pad->id = id;
    }
}
u32 padGetStyleSet(const PadState* pad) { return pad->style; }

// BAR_HOSTTEST_TILT="start:duration:degrees,...": the controller held at 45 degrees and turned like a
// wheel, reaching the angle over 0.25 s. 200 samples per second, as on the console.
namespace {
    float tilt_at(double now) {
        struct Turn { double start, duration; float degrees; };
        static const std::vector<Turn> turns = [] {
            std::vector<Turn> parsed;
            const char* env = std::getenv("BAR_HOSTTEST_TILT");
            for (const std::string& item : split(env != nullptr ? env : "", ',')) {
                const std::vector<std::string> f = split(item, ':');
                if (f.size() == 3) {
                    parsed.push_back(Turn{std::atof(f[0].c_str()), std::atof(f[1].c_str()), (float)std::atof(f[2].c_str())});
                }
            }
            return parsed;
        }();
        float degrees = 0.0f;
        for (const Turn& t : turns) {
            const double in = (now - t.start) / 0.25, out = (t.start + t.duration - now) / 0.25;
            const double k = std::min(1.0, std::min(in, out));
            if (k > 0.0) degrees += t.degrees * (float)k;
        }
        return degrees;
    }
}

Result hidGetSixAxisSensorHandles(HidSixAxisSensorHandle* handles, s32 total, HidNpadIdType id, HidNpadStyleTag style) {
    for (s32 i = 0; i < total; i++) handles[i].type_value = (u32)style << 16 | (u32)id << 8 | (u32)i;
    return 0;
}
Result hidStartSixAxisSensor(HidSixAxisSensorHandle) { return 0; }

// What the controller would feel, once a second while it vibrates.
Result hidInitializeVibrationDevices(HidVibrationDeviceHandle* handles, s32 total, HidNpadIdType id, HidNpadStyleTag style) {
    for (s32 i = 0; i < total; i++) handles[i].type_value = (u32)style << 16 | (u32)id << 8 | (u32)i;
    return 0;
}
Result hidSendVibrationValues(const HidVibrationDeviceHandle* handles, const HidVibrationValue* values, s32 count) {
    static double since = 0.0;
    static float peak = 0.0f;
    static int sent = 0;
    const double now = seconds_since_start();
    if (count > 0 && ((handles[0].type_value >> 8) & 0xFF) % HidNpadIdType_Handheld == 0) {     // port 1
        sent++;
        peak = std::max(peak, values[0].amp_low);
    }
    if (now - since >= 1.0) {
        std::fprintf(stderr, "[hosttest] vibration: %d sent, now %.2f, peak %.2f (%.1f s)\n", sent, values[0].amp_low, peak, now);
        since = now;
        peak = 0.0f;
        sent = 0;
    }
    return 0;
}
// The N64 controller's motor, once a second while it is used: how often it was switched, and its share of the time.
Result hidGetVibrationDeviceInfo(HidVibrationDeviceHandle handle, HidVibrationDeviceInfo* out) {
    *out = {(handle.type_value >> 16) == HidNpadStyleTag_NpadLagon ? 3u : 1u, 0};
    return 0;
}
Result hidSendVibrationGcErmCommand(HidVibrationDeviceHandle, HidVibrationGcErmCommand) { return 0; }
Service* hidGetServiceSession(void) { return nullptr; }
u64 appletGetAppletResourceUserId(void) { return 1; }
Result host_hid_command(u32 id, const void* in, size_t size) {
    static double since = 0.0, switched = 0.0, on_for = 0.0;
    static bool on = false;
    static int sent = 0;
    if (id != 212 || size != 16) {
        std::fprintf(stderr, "[hosttest] hid command %u with %zu bytes?\n", id, size);
        return 1;
    }
    const double now = seconds_since_start();
    if (on) on_for += now - switched;
    switched = now;
    on = *static_cast<const u8*>(in) != 0;
    sent++;
    if (now - since >= 1.0) {
        std::fprintf(stderr, "[hosttest] N64 motor of controller %d: %d commands, on %.0f%% of %.1f s\n",
                     (int)((static_cast<const u32*>(in)[1] >> 8) & 0xFF) + 1, sent, on_for / (now - since) * 100.0, now - since);
        since = now;
        on_for = 0.0;
        sent = 0;
    }
    return 0;
}
size_t hidGetSixAxisSensorStates(HidSixAxisSensorHandle handle, HidSixAxisSensorState* states, size_t count) {
    if ((handle.type_value >> 16) != HidNpadStyleTag_NpadHandheld) return 0;
    const u64 newest = (u64)(seconds_since_start() * 200.0);
    size_t n = 0;
    for (; n < count && n < newest; n++) {
        const double t = (double)(newest - n) / 200.0;
        const float pitch = 0.7853982f, a = tilt_at(t) / 57.29578f, before = tilt_at(t - 0.005) / 57.29578f;
        states[n] = HidSixAxisSensorState{};
        states[n].delta_time = 5000000;
        states[n].sampling_number = newest - n;
        // Turning about the line of sight: the face normal is `pitch` away from it.
        states[n].acceleration = HidVector{std::sin(a), -std::cos(a) * std::cos(pitch), -std::cos(a) * std::sin(pitch)};
        const float w = -(a - before) / 0.005f / 6.2831853f;
        states[n].angular_velocity = HidVector{0.0f, -w * std::sin(pitch), w * std::cos(pitch)};
    }
    return n;
}

u32 __nx_applet_exit_mode = 0;
void appletExit(void) {}
LoaderReturnFn envGetExitFuncPtr(void) { return nullptr; }
u64 padGetButtons(const PadState* pad) { return pad->buttons; }
HidAnalogStickState padGetStickPos(const PadState* pad, unsigned int i) { return pad->sticks[i & 1]; }

// BAR_HOSTTEST_CLOCKS="cpu,gpu[;event@seconds]...": a console whose cores need `cpu` MHz (the game's; the others half) and whose
// GPU needs `gpu` MHz. Events: dock, undock, sysclk (it sets the GPU), nosysclk, cpu=MHz, gpu=MHz, reset (the system's clocks).
// Without it there is no clkrst.
Result clkrstInitialize(void) { return console_clocks().on ? 0 : 1; }
void clkrstExit(void) {}
Result clkrstOpenSession(ClkrstSession* session, PcvModuleId module, u32) { session->module = module == PcvModuleId_GPU ? 1 : 0; return 0; }
void clkrstCloseSession(ClkrstSession*) {}
Result clkrstSetClockRate(ClkrstSession* session, u32 hz) { console_clocks().hz[session->module] = hz; return 0; }
Result clkrstGetClockRate(ClkrstSession* session, u32* out_hz) { *out_hz = (u32)console_clocks().hz[session->module]; return 0; }
Result clkrstGetPossibleClockRates(ClkrstSession*, u32* rates, s32, PcvClockRatesListType* type, s32* count) {
    const u32 list[] = {76800000, 153600000, 230400000, 307200000, 384000000, 460800000, 537600000, 614400000, 691200000, 768000000};
    std::copy(std::begin(list), std::end(list), rates);
    *type = PcvClockRatesListType_Discrete;
    *count = (s32)std::size(list);
    return 0;
}
Result svcSetThreadCoreMask(u32, s32, u32) { return 0; }
Result svcSetThreadPriority(u32, u32) { return 0; }
u64 svcGetSystemTick(void) { return armGetSystemTick(); }
Result svcGetInfo(u64* out, u32, u32, u64 core) {
    static u64 last[4] = {};
    static double idle[4] = {};
    ConsoleClocks& c = console_clocks();
    const u64 now = svcGetSystemTick();
    const double load = std::min(1.0, c.need[0] * (core == 1 ? 1.0 : 0.5) * 1e6 / c.hz[0]);
    if (last[core & 3] != 0) idle[core & 3] += (double)(now - last[core & 3]) * (1.0 - load);
    last[core & 3] = now;
    *out = (u64)idle[core & 3];
    return 0;
}
Result splInitialize(void) { return 0; }
void splExit(void) {}
Result splGetConfig(SplConfigItem, u64* out) { *out = std::getenv("BAR_HOSTTEST_MARIKO") != nullptr ? 3 : 0; return 0; }
Result nvInitialize(void) { return 0; }
void nvExit(void) {}
Result nvOpen(u32* fd, const char*) { *fd = 1; return 0; }
Result nvClose(u32) { return 0; }
Result nvIoctl(u32, u32, void* argp) {
    ConsoleClocks& c = console_clocks();
    *(u32*)argp = (u32)(1000.0 * std::min(1.0, c.need[1] * 1e6 / c.hz[1]));
    return 0;
}

} // extern "C"
