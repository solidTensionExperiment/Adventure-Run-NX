// platform/clocks_switch.cpp - the CPU's and the GPU's clocks while the game runs.
//
// Applications run at a 1020 MHz CPU by default, and in handheld mode with a GPU of 307 to 460 MHz. The recompiled game,
// the RSP audio microcode and GLideN64's command processing are all CPU-bound, so settings.ini cpu_boost=1 (the default)
// raises the CPU to 1785 MHz, the clock of the console's own boost mode. That is all in docked mode, and in handheld mode
// with auto_clock=0.
//
// In handheld mode with auto_clock=1 (the default; Options > Video > More Options) both follow the load: a thread
// reads four times a second how busy the cores of the game are (each core's idle ticks) and the GPU (nvhost, as Status
// Monitor does), and clock_policy.h decides. The GPU stays within what sys-clk allows on battery: 460.8 MHz, 614.4 MHz on
// the newer consoles (Mariko). Memory is left to the system.
//
// sys-clk goes first: when it sets the CPU's or the GPU's clock for this title, by a profile or an override, the port
// leaves both alone. So it does when somebody else keeps changing them.
//
// Everything goes back to what it was in the HOME menu and on exit.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include <switch.h>

#include "clock_policy.h"
#include "platform.h"
#include "port_menu.h"
#include "sysclk_client.h"

namespace {
    constexpr u32 kBoostHz = 1785000000;
    constexpr u32 kDockedGpuHz = 768000000;
    constexpr double kGpuFloorMhz = 307.0, kGpuCapErista = 460.8, kGpuCapMariko = 614.4;
    constexpr u32 kGpuLoadIoctl = 0x80044715;       // NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD: 0 to 1000
    constexpr int kCores = 3;                       // threads_switch.c: 0 system and audio, 1 the game, 2 graphics

    using Clock = std::chrono::steady_clock;

    struct Module {
        const char* name;
        PcvModuleId id;
        ClkrstSession session{};
        bool open = false;
        u32 base = 0;       // before the port touched it
        u32 ours = 0;       // what the port last set, 0 = nothing
        int foreign = 0;    // how often it was then something else, lately
        std::chrono::steady_clock::time_point foreign_at{};

        u32 now() {
            u32 hz = 0;
            return open && R_SUCCEEDED(clkrstGetClockRate(&session, &hz)) ? hz : 0;
        }
        void set(u32 hz, const char* why) {
            if (!open || hz == 0) return;
            const u32 before = now();
            if (before != hz) {
                const Result rc = clkrstSetClockRate(&session, hz);
                std::printf("[bar-nx] %s clock %u -> %u MHz (%s)%s\n", name, before / 1000000, hz / 1000000, why, R_FAILED(rc) ? " refused" : "");
            }
            // The clock there is may not be exactly the one asked for.
            ours = now();
        }
        void give_back(const char* why) {
            if (ours != 0) set(base, why);
            ours = 0;
        }
    };

    std::mutex g_mutex;
    Module g_cpu{"CPU", PcvModuleId_CpuBus}, g_gpu{"GPU", PcvModuleId_GPU};
    bar::nx::ClockGovernor g_cpu_governor, g_gpu_governor;
    enum class Mode { None, Docked, Fixed, Auto, Taken };
    Mode g_mode = Mode::None;
    bool g_started = false, g_in_focus = true, g_foreign = false;
    std::atomic<bool> g_taken{false}, g_stop{false};
    std::thread g_thread;
    Clock::time_point g_quiet_until{};      // the system changes the clocks itself for a moment
    unsigned g_changes = 0;

    bool open_module(Module& m) {
        const Result rc = clkrstOpenSession(&m.session, m.id, 3);
        if (R_FAILED(rc)) {
            std::fprintf(stderr, "[bar-nx] clocks: no session for the %s (0x%x)\n", m.name, rc);
            return false;
        }
        m.open = true;
        m.base = m.now();
        return true;
    }

    bool mariko() {
        static const bool is = [] {
            u64 type = 0;
            if (R_FAILED(splInitialize())) return false;
            const Result rc = splGetConfig(SplConfigItem_HardwareType, &type);
            splExit();
            return R_SUCCEEDED(rc) && type >= 2;    // 0 Icosa and 1 Copper are Erista
        }();
        return is;
    }

    // The GPU's clocks that the console offers, in MHz.
    std::vector<double> gpu_steps() {
        const double cap = mariko() ? kGpuCapMariko : kGpuCapErista;
        std::vector<double> steps;
        u32 rates[32] = {};
        s32 count = 0;
        PcvClockRatesListType type;
        if (R_SUCCEEDED(clkrstGetPossibleClockRates(&g_gpu.session, rates, 32, &type, &count)) && type == PcvClockRatesListType_Discrete) {
            for (s32 i = 0; i < count; i++) {
                const double mhz = rates[i] / 1e6;
                if (mhz >= kGpuFloorMhz && mhz <= cap + 0.1) steps.push_back(mhz);
            }
            std::sort(steps.begin(), steps.end());
        }
        if (steps.empty()) steps = {307.2, 384.0, 460.8};
        return steps;
    }

    u32 hertz(const bar::nx::ClockGovernor& governor) { return (u32)(governor.mhz() * 1e6 + 0.5); }

    // ---- The load ---------------------------------------------------------------------------------
    struct Load {
        double core[kCores] = {};
        double gpu = -1.0;
        double cpu() const { return *std::max_element(core, core + kCores); }
    };

    // The idle time of a core can only be asked for on that core.
    class LoadMeter {
    public:
        LoadMeter() {
            if (R_SUCCEEDED(nvInitialize())) {
                nv_ = true;
                gpu_ = R_SUCCEEDED(nvOpen(&fd_, "/dev/nvhost-ctrl-gpu"));
            }
            if (!gpu_) std::printf("[bar-nx] clocks: the GPU's load cannot be read\n");
        }
        ~LoadMeter() {
            if (gpu_) nvClose(fd_);
            if (nv_) nvExit();
        }
        void sample() {
            for (int core = 0; core < kCores; core++) {
                u64 idle = 0;
                if (R_FAILED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core)) ||
                    R_FAILED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, (u64)core))) {
                    continue;
                }
                const u64 now = svcGetSystemTick();
                if (at_[core] != 0 && now > at_[core]) {
                    spent_[core] += now - at_[core];
                    idle_[core] += std::min(idle - was_idle_[core], now - at_[core]);
                }
                at_[core] = now;
                was_idle_[core] = idle;
            }
            svcSetThreadCoreMask(CUR_THREAD_HANDLE, 0, 1u << 0);
            u32 load = 0;
            if (gpu_ && R_SUCCEEDED(nvIoctl(fd_, kGpuLoadIoctl, &load)) && load <= 1000) {
                gpu_sum_ += load / 1000.0;
                gpu_count_++;
            }
        }
        // Since the last call.
        Load take() {
            Load load;
            for (int core = 0; core < kCores; core++) {
                load.core[core] = spent_[core] != 0 ? 1.0 - (double)idle_[core] / (double)spent_[core] : 0.0;
                spent_[core] = idle_[core] = 0;
            }
            // Nothing at all while the game draws would be a reading that does not work.
            if (gpu_count_ > 0 && gpu_sum_ > 0.0) load.gpu = gpu_sum_ / gpu_count_;
            gpu_sum_ = 0.0;
            gpu_count_ = 0;
            return load;
        }

    private:
        bool nv_ = false, gpu_ = false;
        u32 fd_ = 0;
        u64 at_[kCores] = {}, was_idle_[kCores] = {}, spent_[kCores] = {}, idle_[kCores] = {};
        double gpu_sum_ = 0.0;
        int gpu_count_ = 0;
    };

    // ---- What applies now -------------------------------------------------------------------------
    void enter(Mode mode) {
        if (mode == g_mode) return;
        static const char* const kNames[] = {"none", "docked", "handheld, fixed", "handheld, automatic", "left to sys-clk"};
        std::printf("[bar-nx] clocks: %s\n", mode == Mode::Taken && g_foreign ? "left to whoever else sets them" : kNames[(int)mode]);
        const u32 fixed_cpu = bar::nx::settings().cpu_boost != 0 ? kBoostHz : g_cpu.base;
        const bool from_dock = g_mode == Mode::Docked;
        g_mode = mode;
        g_cpu.foreign = g_gpu.foreign = 0;
        g_taken.store(mode == Mode::Taken, std::memory_order_relaxed);
        switch (mode) {
            case Mode::None: break;
            case Mode::Docked:
                g_cpu.set(fixed_cpu, "docked");
                // The system has set the docked clock when the console was docked. Should it still have the handheld one:
                if (g_gpu.ours != 0 && g_gpu.now() == g_gpu.ours) g_gpu.set(kDockedGpuHz, "docked");
                g_gpu.ours = 0;
                break;
            case Mode::Fixed:
                g_cpu.set(fixed_cpu, "fixed");
                g_gpu.give_back("fixed");
                break;
            case Mode::Auto:
                if (from_dock || g_gpu.ours == 0) g_gpu.base = g_gpu.now();
                g_cpu_governor.reset({1020.0, 1224.0, 1428.0, 1581.0, 1785.0}, fixed_cpu / 1e6);
                g_gpu_governor.reset(gpu_steps(), g_gpu.base / 1e6);
                g_cpu.set(hertz(g_cpu_governor), "automatic");
                g_gpu.set(hertz(g_gpu_governor), "automatic");
                break;
            case Mode::Taken: {
                // What it does not set goes back to where it would be without the port's management.
                const bar::nx::SysClk theirs = bar::nx::sysclk_ask();
                if (!g_foreign && !theirs.cpu) g_cpu.set(fixed_cpu, "fixed");
                if (!g_foreign && !theirs.gpu) g_gpu.give_back("fixed");
                g_cpu.ours = g_gpu.ours = 0;
                break;
            }
        }
    }

    Mode wanted() {
        const bool handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
        if (!handheld) return Mode::Docked;
        if (!bar::nx::auto_clock_now()) return Mode::Fixed;
        const bar::nx::SysClk theirs = bar::nx::sysclk_ask();
        return g_foreign || theirs.cpu || theirs.gpu ? Mode::Taken : Mode::Auto;
    }

    // Whether the clock is still what the port set. The system resets it now and then (a charger, for one), which is put right;
    // the third time within a minute somebody else means it.
    void check_ours(Module& m) {
        const u32 now = m.now();
        if (m.ours == 0 || now == 0 || now == m.ours) return;
        std::printf("[bar-nx] clocks: the %s is at %u MHz, not at %u\n", m.name, now / 1000000, m.ours / 1000000);
        if (Clock::now() - m.foreign_at > std::chrono::seconds(60)) m.foreign = 0;
        m.foreign_at = Clock::now();
        if (++m.foreign >= 3) g_foreign = true;
        else m.set(m.ours, "again");
    }

    void apply(Module& m, bar::nx::ClockGovernor& governor, double load, bool race, double seconds) {
        if (!governor.tick(load, race, seconds)) return;
        char why[32];
        std::snprintf(why, sizeof(why), "%.0f%% busy", load * 100.0);
        m.set(hertz(governor), why);
    }

    void run() {
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2C);      // it has next to nothing to do, but on cores that are busy
        LoadMeter meter;
        Load reported;
        uint32_t frames = bar::nx::drawn_frames();
        int reports = 0, ticks = 0;
        bool docked = appletGetOperationMode() != AppletOperationMode_Handheld;
        auto last = Clock::now();
        while (!g_stop.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            meter.sample();
            if (++ticks % 4 != 0 && !(ticks % 2 == 0 && (g_cpu_governor.watching() || g_gpu_governor.watching()))) continue;
            const auto now = Clock::now();
            const double seconds = std::min(std::chrono::duration<double>(now - last).count(), 2.0);
            last = now;
            const Load load = meter.take();
            const uint32_t drawn = bar::nx::drawn_frames();
            const double pace = (drawn - frames) / std::max(seconds, 0.1);
            frames = drawn;

            std::lock_guard lock{g_mutex};
            if (!g_in_focus) continue;
            if (const bool now_docked = appletGetOperationMode() != AppletOperationMode_Handheld; now_docked != docked) {
                docked = now_docked;
                g_quiet_until = now + std::chrono::seconds(2);
                g_foreign = false;
            }
            if (now < g_quiet_until) continue;
            const unsigned changes = bar::nx::video_changes();
            const bool changed = changes != g_changes;
            if (changed) {
                g_changes = changes;
                g_foreign = false;
                bar::nx::sysclk_connect();
            }
            enter(wanted());
            if (changed) {
                g_cpu_governor.watch();
                g_gpu_governor.watch();
            }
            if (g_mode != Mode::Auto) continue;
            check_ours(g_cpu);
            check_ours(g_gpu);
            if (g_foreign) continue;

            // In a pause the race's work is not there: that it takes less then says nothing.
            const bool race = bar::nx::race_now(), idle = race && (!bar::nx::driving_now() || bar::nx::port_menu_open());
            const auto told = [&](double l) { return idle && l < bar::nx::ClockGovernor::kHigh ? -1.0 : l; };
            const double cpu = load.cpu();
            double gpu = load.gpu;
            // Without the GPU's load: slow, and not because of the CPU.
            if (gpu < 0.0 && race && !idle && pace < 24.0 && cpu < 0.85) gpu = 0.95;
            apply(g_cpu, g_cpu_governor, told(cpu), race, seconds);
            apply(g_gpu, g_gpu_governor, told(gpu), race, seconds);
            if (++reports >= 5) {
                reports = 0;
                std::printf("[bar-nx] clocks: CPU %u MHz, cores %.0f%% %.0f%% %.0f%%; GPU %u MHz, %.0f%%; %.0f frames/s%s%s\n", g_cpu.ours / 1000000,
                            load.core[0] * 100.0, load.core[1] * 100.0, load.core[2] * 100.0, g_gpu.ours / 1000000, load.gpu * 100.0, pace,
                            race ? idle ? ", pause" : ", race" : "", g_cpu_governor.watching() || g_gpu_governor.watching() ? ", watching" : "");
            }
        }
    }
}

bool bar::nx::clocks_taken() {
    return g_taken.load(std::memory_order_relaxed);
}

void bar::nx::clocks_start() {
    std::lock_guard lock{g_mutex};
    if (g_started) {
        return;
    }
    const Result rc = clkrstInitialize();
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[bar-nx] clkrst unavailable (0x%x): the clocks stay as they are\n", rc);
        return;
    }
    const bool cpu = open_module(g_cpu), gpu = open_module(g_gpu);
    if (!cpu && !gpu) {
        clkrstExit();
        return;
    }
    std::printf("[bar-nx] clocks: CPU %u MHz, GPU %u MHz at the start\n", g_cpu.base / 1000000, g_gpu.base / 1000000);
    g_started = true;
    g_changes = video_changes();
    sysclk_connect();
    enter(wanted());
    g_thread = std::thread(run);
}

// The HOME menu suspends the game: it gets the previous clocks back meanwhile, and the game's again
// when the game is in focus (the system may also have changed them while it was away).
void bar::nx::clocks_focus(bool in_focus) {
    std::lock_guard lock{g_mutex};
    if (!g_started || in_focus == g_in_focus) {
        return;
    }
    g_in_focus = in_focus;
    if (!in_focus) {
        g_cpu.give_back("out of focus");
        // Docked, the GPU is the system's own.
        if (g_mode == Mode::Auto) g_gpu.give_back("out of focus");
        g_mode = Mode::None;
        return;
    }
    g_foreign = false;
    sysclk_connect();
    g_quiet_until = Clock::now() + std::chrono::milliseconds(500);
}

void bar::nx::clocks_restore() {
    g_stop.store(true);
    if (g_thread.joinable()) g_thread.join();
    std::lock_guard lock{g_mutex};
    if (!g_started) {
        return;
    }
    g_cpu.give_back("exit");
    if (g_mode == Mode::Auto) g_gpu.give_back("exit");
    for (Module* m : {&g_cpu, &g_gpu}) {
        if (m->open) clkrstCloseSession(&m->session);
        m->open = false;
    }
    clkrstExit();
    g_started = false;
}
