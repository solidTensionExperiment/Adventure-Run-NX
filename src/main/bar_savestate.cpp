// bar_savestate.cpp - save states: the whole game, taken at any moment and put back later, also after a restart.
//
// The N64's memory is not all there is. The recompiled code runs on native threads, so where each of the game's threads
// is cannot be read from memory, and the runtime keeps things of its own. What makes a state possible:
//
//   * Recompiled code keeps nothing in native variables across a call: registers are in a recomp_context, the stack is in
//     the N64's memory. A thread that waits at the same call of the same function, with the saved registers and memory,
//     goes on as the saved one would have.
//   * There are five threads, and four of them always end up waiting in the same receive: the fault handler, the
//     scheduler (_uvScMain) and the audio manager (uvAudioMgrThreadFunc), or idling (Thread_Kernel). The audio
//     manager all but always waits for the scheduler to finish the task it has queued for the next retrace. That task may
//     be there: until it is started it is only data in the N64's memory.
//   * The fifth, the game itself, comes by the top of its main loop (func_80000450, decomp src/game_init.c) between two
//     frames, in every screen. bar_main_loop is called there (scripts/fix-recompiled.sh, rule V).
//
// So a request waits there until everything else is quiet - no graphics or audio task under way, no message on its way,
// the threads where they should be - usually one or two frames. Then it copies: the 8 MB, the port's own memory
// above them, each thread's registers and address (the audio manager is a relocated module: it can be elsewhere when the
// state comes back), where the modules are loaded, the runtime's clock, events and picture registers
// (ultramodern/src/savestate.cpp), and what the port's code remembers about the scene and the controllers.
// Not in it: the Controller Pak files. Loading does not undo a save the game made there.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "librecomp/overlays.hpp"
#include "recomp.h"
#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"

#include "bar_savestate.h"

extern "C" {
    void yield_self_1ms(uint8_t* rdram);
    int32_t bar_scene_flags(void);                              // os_unimpl_stubs.cpp
    void bar_set_scene_flags(int32_t state, int32_t flags);
    void bar_menus_saving(uint8_t* rdram, int done);            // bar_menus.cpp
    void bar_menus_state_loaded(uint8_t* rdram);
    uint32_t bar_controls_state(uint8_t* data, uint32_t size, int load);   // bar_controller.cpp: its size; copies when given
}

namespace {
    using namespace bar::state;

    // decomp src/sched.c
    constexpr uint32_t kScheduler = 0x8002F4F8;     // OSSched* gScheduler
    constexpr uint32_t kAudioTask = 0x8002EDF8;     // the audio task in hand
    constexpr uint32_t kGraphicsTasks = 0x8002EE00; // the two pictures in hand
    constexpr uint32_t kRspStatus = 0x8002F251, kRdpStatus = 0x8002F252;
    constexpr int kInterruptQueue = 0x40, kValidCount = 0x8;
    constexpr uint32_t kSettings = 0x80025CF0;      // gGameSettings
    constexpr int kAudioSection = 230, kAudioDone = 0x5628;     // uvaudiomgr_rom, its queue of finished tasks

    constexpr uint32_t kMemory = 0x800000;
    constexpr uint32_t kPortMemory = 0x80FFE000, kPortMemoryEnd = 0x81000000;   // bar_menus.cpp, bar_controller.cpp
    constexpr uint32_t kFormat = 1;
    constexpr int kLimitMs = 3000;
    constexpr int kFramesAfterLoad = 6;             // both of the game's framebuffers have the new scene by then

    enum class Request { None, Save, Load, Settle };
    std::mutex g_mutex;
    std::atomic<Request> g_request{Request::None};
    std::atomic<Progress> g_progress{Progress::None};
    std::atomic<bool> g_pause{true};
    std::vector<uint8_t> g_data;
    Info g_info;

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }

    struct SavedThread {
        int32_t id = 0;
        uint32_t address = 0;
        int32_t waiting = 0;        // in a receive; otherwise ready to run
        recomp_context registers;
    };

    // Why the game cannot be copied right now; null when it can.
    const char* busy(uint8_t* rdram, const std::vector<UltraThreadContext*>& threads) {
        const auto word = [rdram](uint32_t address) { return (uint32_t)MEM_W(0, at(address)); };
        const uint32_t scheduler = word(kScheduler);
        if (scheduler == 0 || threads.size() != 4) return "threads";
        if (ultramodern::messages_or_tasks_pending()) return "a message or picture under way";
        if (word(kAudioTask) != 0 || word(kGraphicsTasks) != 0 || word(kGraphicsTasks + 4) != 0) return "a task in the scheduler";
        if (MEM_BU(0, at(kRspStatus)) != 0 || MEM_BU(0, at(kRdpStatus)) != 0) return "RSP or RDP";
        if (word(scheduler + kInterruptQueue + kValidCount) != 0) return "the scheduler's queue";
        for (const UltraThreadContext* context : threads) {
            const OSThread* const thread = TO_PTR(OSThread, context->self);
            const recomp_context* const registers = (const recomp_context*)context->registers;
            if (registers == nullptr) return "a thread that has not started";
            if (thread->queue == ultramodern::running_queue) {
                if (thread->id != 1) return "a thread about to run";
                continue;
            }
            if ((uint32_t)thread->queue != (uint32_t)registers->r4) return "a thread elsewhere";
            if (thread->id == 3 && (uint32_t)thread->queue != (uint32_t)section_addresses[kAudioSection] + kAudioDone) {
                return "the audio manager";
            }
        }
        return nullptr;
    }

    // ---- Bytes -----------------------------------------------------------------------------------
    void put(std::vector<uint8_t>& out, const void* data, size_t size) {
        const uint8_t* const bytes = (const uint8_t*)data;
        out.insert(out.end(), bytes, bytes + size);
    }
    template <typename T> void put(std::vector<uint8_t>& out, const T& value) { put(out, &value, sizeof(value)); }

    struct Reader {
        const std::vector<uint8_t>& in;
        size_t at = 0;
        bool ok = true;
        const uint8_t* take(size_t size) {
            if (!ok || in.size() - at < size) {
                ok = false;
                return nullptr;
            }
            at += size;
            return in.data() + at - size;
        }
        template <typename T> void get(T& value) {
            if (const uint8_t* const from = take(sizeof(value))) std::memcpy(&value, from, sizeof(value));
        }
    };

    SavedThread saved_thread(uint8_t* rdram, int32_t address, const recomp_context& registers) {
        const OSThread* const thread = TO_PTR(OSThread, address);
        SavedThread saved;
        saved.id = thread->id;
        saved.address = (uint32_t)address;
        saved.waiting = thread->queue != ultramodern::running_queue ? 1 : 0;
        std::memcpy(&saved.registers, &registers, sizeof(registers));
        saved.registers.f_odd = nullptr;
        return saved;
    }

    std::vector<uint8_t> save(uint8_t* rdram, recomp_context* ctx, const std::vector<UltraThreadContext*>& threads) {
        std::vector<uint8_t> out;
        out.reserve(kMemory + 0x10000);
        put(out, kFormat);
        put(out, (uint32_t)sizeof(recomp_context));
        ultramodern::SavedRuntime runtime;
        ultramodern::save_runtime(rdram, runtime);
        put(out, runtime);
        put(out, saved_thread(rdram, ultramodern::this_thread(), *ctx));
        for (const UltraThreadContext* context : threads) {
            put(out, saved_thread(rdram, context->self, *(const recomp_context*)context->registers));
        }
        const std::vector<int32_t> sections = recomp::overlays::get_loaded_sections();
        put(out, (uint32_t)sections.size());
        put(out, sections.data(), sections.size() * sizeof(int32_t));
        put(out, bar_scene_flags());
        std::vector<uint8_t> controls(bar_controls_state(nullptr, 0, 0));
        bar_controls_state(controls.data(), (uint32_t)controls.size(), 0);
        put(out, (uint32_t)controls.size());
        put(out, controls.data(), controls.size());
        put(out, rdram, kMemory);
        put(out, rdram + (kPortMemory & 0x1FFFFFFF), kPortMemoryEnd - kPortMemory);
        return out;
    }

    // Three pointers to modules' tables are not in the N64's memory: the recompiled uvgfxstate, uvsprt, uvimtx and uvfont keep
    // them at the address their section was linked for (all such accesses in RecompiledFuncs, 2026-12-23). In another scene a
    // module can be elsewhere; with those of the scene before, a Beetle Battle loaded by a new process jumped into nothing.
    // They are what uvLoadModule gave, which the game's table of files has too (decomp src/module.c, src/file_manager.c).
    void restore_linked_pointers(uint8_t* rdram) {
        const auto word = [rdram](uint32_t address) { return (uint32_t)MEM_W(0, at(address)); };
        const uint32_t files = word(0x8002D9B4);        // gFormFiles: 12 bytes a kind (tag, count, entries); an entry is 16, its address at 4
        uint32_t entries = 0;
        for (uint32_t kind = 0; kind < 32 && entries == 0; kind++) {
            if (word(files + kind * 12) == 0x55564D4F) entries = word(files + kind * 12 + 8);      // UVMO
        }
        constexpr struct { uint32_t address, tag; } kLinked[] = {
            {0x86402560, 0x474D4752}, {0x86402568, 0x53544154}, {0x8510578C, 0x4342434B}};    // GMGR, STAT, CBCK
        const uint32_t names = word(0x8002DA70), modules = word(0x8002DA78);    // gModuleNameTags, gModuleCount
        for (const auto& linked : kLinked) {
            uint32_t module = 0;
            while (module < modules && word(names + module * 4) != linked.tag) module++;
            MEM_W(0, at(linked.address)) = entries != 0 && module < modules ? (int32_t)word(entries + module * 16 + 4) : 0;
        }
    }

    // Nothing changes unless all of it can be used.
    const char* load(uint8_t* rdram, recomp_context* ctx, const std::vector<UltraThreadContext*>& threads, const std::vector<uint8_t>& data) {
        Reader in{data};
        uint32_t format = 0, context_size = 0, count = 0, controls_size = 0;
        in.get(format);
        in.get(context_size);
        if (format != kFormat || context_size != sizeof(recomp_context)) return "made by another version";
        ultramodern::SavedRuntime runtime;
        in.get(runtime);
        SavedThread self, others[4];
        in.get(self);
        for (SavedThread& other : others) in.get(other);
        in.get(count);
        if (!in.ok || count > 4096) return "damaged";
        std::vector<int32_t> sections(count);
        if (const uint8_t* const from = in.take(count * sizeof(int32_t))) std::memcpy(sections.data(), from, count * sizeof(int32_t));
        int32_t scene = 0;
        in.get(scene);
        in.get(controls_size);
        const uint8_t* const controls = in.take(controls_size);
        const uint8_t* const memory = in.take(kMemory);
        const uint8_t* const port_memory = in.take(kPortMemoryEnd - kPortMemory);
        if (!in.ok || in.at != data.size()) return "damaged";
        if (controls_size != bar_controls_state(nullptr, 0, 0)) return "made by another version";

        // Which native thread goes on as which of the saved ones.
        UltraThreadContext* const own = TO_PTR(OSThread, ultramodern::this_thread())->context;
        UltraThreadContext* match[4] = {};
        for (int i = 0; i < 4; i++) {
            for (UltraThreadContext* context : threads) {
                const OSThread* const thread = TO_PTR(OSThread, context->self);
                if (thread->id == others[i].id && (thread->queue != ultramodern::running_queue) == (others[i].waiting != 0)) match[i] = context;
            }
            if (match[i] == nullptr) return "other threads";
        }
        if (self.address != (uint32_t)ultramodern::this_thread() || !recomp::overlays::set_loaded_sections(sections)) return "damaged";

        std::memcpy(rdram, memory, kMemory);
        std::memcpy(rdram + (kPortMemory & 0x1FFFFFFF), port_memory, kPortMemoryEnd - kPortMemory);
        restore_linked_pointers(rdram);
        const auto restore = [](recomp_context& to, const recomp_context& from) {
            uint32_t* const odd = to.f_odd;     // into the context itself
            std::memcpy(&to, &from, sizeof(to));
            to.f_odd = odd;
        };
        restore(*ctx, self.registers);
        TO_PTR(OSThread, (int32_t)self.address)->context = own;
        for (int i = 0; i < 4; i++) {
            UltraThreadContext& context = *match[i];
            restore(*(recomp_context*)context.registers, others[i].registers);
            context.self = (int32_t)others[i].address;
            TO_PTR(OSThread, context.self)->context = &context;
            if (others[i].waiting != 0) {
                context.moved_queue = (int32_t)others[i].registers.r4;
                context.moved_message = (int32_t)others[i].registers.r5;
                context.moved = true;
            }
        }
        ultramodern::load_runtime(rdram, runtime);
        bar_set_scene_flags(MEM_W(0xA4, at(kSettings)), scene);
        bar_controls_state(const_cast<uint8_t*>(controls), controls_size, 1);
        bar_menus_state_loaded(rdram);
        return nullptr;
    }

    void answer(uint8_t* rdram, Progress progress) {
        const int32_t state = MEM_W(0xA4, at(kSettings));
        const bool racing = (state == 5 || state == 6) && MEM_H(0x86, at(kSettings)) == 0;      // not in its pause menu
        if (g_pause.load() || (progress == Progress::Loaded && racing)) ultramodern::set_paused(true);
        g_request.store(Request::None);
        g_progress.store(progress);
    }
}

void bar::state::request_save(bool pause) {
    g_pause.store(pause);
    g_progress.store(Progress::Waiting);
    g_request.store(Request::Save);
}

void bar::state::request_load(std::vector<uint8_t> state, bool pause) {
    g_pause.store(pause);
    {
        std::lock_guard lock{g_mutex};
        g_data = std::move(state);
    }
    g_progress.store(Progress::Waiting);
    g_request.store(Request::Load);
}

bar::state::Progress bar::state::progress() {
    return g_progress.load();
}

bool bar::state::cancel() {
    std::lock_guard lock{g_mutex};      // not while a state is being taken or put back
    // Nor after it: the game has the state then, only its first pictures are still to come.
    if (g_progress.load() != Progress::Waiting || g_request.load() == Request::Settle) return false;
    g_request.store(Request::None);
    g_progress.store(Progress::None);
    g_data = {};
    return true;
}

std::vector<uint8_t> bar::state::take_saved(Info& info) {
    std::lock_guard lock{g_mutex};
    info = g_info;
    return std::move(g_data);
}

void bar::state::finish() {
    g_progress.store(Progress::None);
}

// The top of the game's main loop, between two of its frames (rule V).
extern "C" void bar_text_frame(uint8_t* rdram);     // bar_text.cpp
extern "C" void bar_language_frame(uint8_t* rdram); // bar_portuguese.cpp
extern "C" void bar_main_loop(uint8_t* rdram, recomp_context* ctx) {
    bar_text_frame(rdram);
    bar_language_frame(rdram);
    if (g_request.load(std::memory_order_relaxed) == Request::None) {
        return;
    }
    static int frames = 0;
    if (g_request.load() == Request::Settle) {
        if (--frames <= 0) answer(rdram, Progress::Loaded);
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed_ms = [&start] {
        return (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    };
    for (;;) {
        const std::vector<UltraThreadContext*> threads = ultramodern::live_threads(rdram);
        const char* const why = busy(rdram, threads);
        if (why == nullptr) {
            std::lock_guard lock{g_mutex};
            const Request request = g_request.load();
            const int waited = elapsed_ms();
            if (request == Request::Save) {
                bar_menus_saving(rdram, 0);
                g_data = save(rdram, ctx, threads);
                bar_menus_saving(rdram, 1);
                g_info = {MEM_W(0xA4, at(kSettings)), MEM_W(0x44, at(kSettings)), MEM_W(0x24, at(kSettings))};
                std::fprintf(stderr, "[bar] state: saved, %d ms after %d ms of waiting\n", elapsed_ms() - waited, waited);
                answer(rdram, Progress::Taken);
            } else if (request == Request::Load) {
                const char* const error = load(rdram, ctx, threads, g_data);
                g_data = {};
                if (error != nullptr) {
                    std::fprintf(stderr, "[bar] state: cannot be loaded: %s\n", error);
                    answer(rdram, Progress::Failed);
                } else {
                    std::fprintf(stderr, "[bar] state: loaded, %d ms after %d ms of waiting; game state %d, track %d\n",
                                 elapsed_ms() - waited, waited, MEM_W(0xA4, at(kSettings)), MEM_W(0x44, at(kSettings)));
                    frames = kFramesAfterLoad;
                    g_request.store(Request::Settle);
                }
            }
            return;
        }
        if (g_request.load() == Request::None) return;      // given up
        if (elapsed_ms() >= kLimitMs) {
            std::fprintf(stderr, "[bar] state: not possible now: %s\n", why);
            std::lock_guard lock{g_mutex};
            if (g_request.load() != Request::None) answer(rdram, Progress::Failed);
            g_data = {};
            return;
        }
        yield_self_1ms(rdram);
    }
}
