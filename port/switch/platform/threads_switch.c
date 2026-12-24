// platform/threads_switch.c - threading fixes for libnx that the N64 runtime needs.
//
// 1. Stack size. libnx gives every pthread (and therefore every std::thread) a 128 KiB stack; Linux
//    gives 8 MiB and Windows 1 MiB. Recompiled N64 functions have large frames and call each other
//    deeply, so the game threads overflow 128 KiB. std::thread cannot take attributes, so the link
//    uses -Wl,--wrap=pthread_create and every thread created without explicit attributes gets 1 MiB.
// 2. pthread_detach. libnx leaves it unimplemented (ENOSYS), which makes std::thread::detach() throw.
//    A detached thread here is simply never joined; it lives until the process exits.
// 3. Core placement. libnx starts every thread on the process's default core (0). ultramodern names
//    its threads, so they are placed by role:
//      core 0: main thread (SDL event pump, input), SDL's audio thread, the RSP audio task thread
//              and the preemption timer - all mostly asleep - and the one that looks for an update
//      core 1: the N64 game threads (only one runs at a time), VI and timer threads
//      core 2: "Gfx Thread" (GLideN64 + all OpenGL work)
//    Horizon does not time-slice between priorities on a core: a busy game thread (High) would
//    keep a Normal-priority thread on the same core from ever running. The RSP audio task runs
//    beside the game, as the real RSP does, and the preemption timer - whose whole purpose is to
//    interrupt a busy game thread - must not sit behind it either.
// 4. Priorities. ultramodern's ThreadPriority (Low..Critical) maps to Horizon priorities, where a
//    lower number is more urgent (0x2C is libnx's main thread, 0x3B the default for new threads).
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0).
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#define BAR_THREAD_STACK_SIZE (1024 * 1024)

// 5. A list of the threads that nobody has joined. Before the loader puts another program into this process, all of them have to have
//    ended and to be joined, the detached ones too: a libnx thread's stack is mapped out of the heap until then (restart_switch.cpp).
typedef struct Started {
    pthread_t thread;
    void* (*start)(void*);
    void* arg;
    volatile bool ended;
    struct Started* next;
} Started;
static Started* g_started = NULL;
static Mutex g_started_lock;
static __thread Started* g_own = NULL;

static void* run_started(void* own) {
    g_own = (Started*)own;
    void* const result = g_own->start(g_own->arg);
    g_own->ended = true;
    return result;
}

// Ends the calling thread where it is, without unwinding (ultramodern/src/threads.cpp).
void __attribute__((noreturn)) bar_nx_exit_thread(void) {
    if (g_own != NULL) g_own->ended = true;
    pthread_exit(NULL);
    __builtin_unreachable();
}

int __real_pthread_join(pthread_t thread, void** result);
int __wrap_pthread_join(pthread_t thread, void** result) {
    const int rc = __real_pthread_join(thread, result);
    mutexLock(&g_started_lock);
    for (Started** at = &g_started; rc == 0 && *at != NULL; at = &(*at)->next) {
        if ((*at)->thread != thread) continue;
        Started* const gone = *at;
        *at = gone->next;
        free(gone);
        break;
    }
    mutexUnlock(&g_started_lock);
    return rc;
}

int bar_nx_join_threads(int ms) {
    for (;; ms -= 10) {
        int running = 0;
        Started* ended = NULL;
        mutexLock(&g_started_lock);
        for (Started* s = g_started; s != NULL; s = s->next) {
            if (!s->ended) running++;
            else ended = s;
        }
        const pthread_t thread = ended != NULL ? ended->thread : NULL;
        mutexUnlock(&g_started_lock);
        if (ended != NULL) {
            if (__wrap_pthread_join(thread, NULL) != 0) return running + 1;
            continue;
        }
        if (running == 0 || ms <= 0) return running;
        svcSleepThread(10000000);
    }
}

int __real_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg);

int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    Started* const own = (Started*)calloc(1, sizeof(Started));
    if (own == NULL) return ENOMEM;
    own->start = start;
    own->arg = arg;
    pthread_attr_t sized;
    if (attr == NULL) {
        pthread_attr_init(&sized);
        pthread_attr_setstacksize(&sized, BAR_THREAD_STACK_SIZE);
    }
    mutexLock(&g_started_lock);
    const int result = __real_pthread_create(&own->thread, attr != NULL ? attr : &sized, run_started, own);
    if (result == 0) {
        *thread = own->thread;
        own->next = g_started;
        g_started = own;
    }
    mutexUnlock(&g_started_lock);
    if (result != 0) free(own);
    if (attr == NULL) pthread_attr_destroy(&sized);
    return result;
}

int __wrap_pthread_detach(pthread_t thread) {
    (void)thread;
    return 0;
}

#define SYSTEM_CORE 0
#define GAME_CORE   1
#define GFX_CORE    2

// Horizon priority for the preemption timer: it sleeps 2 ms at a time and must preempt anything.
#define PREEMPT_PRIORITY 0x2C

static int core_for(const char* name) {
    if (strcmp(name, "Gfx Thread") == 0) {
        return GFX_CORE;
    }
    if (strcmp(name, "SP Task Thread") == 0 || strcmp(name, "BAR Preempt") == 0 || strcmp(name, "BAR Update") == 0) {
        return SYSTEM_CORE;
    }
    static const char* const game_side[] = {"VI Thread", "Timer Thread", "Game"};
    for (size_t i = 0; i < sizeof(game_side) / sizeof(game_side[0]); i++) {
        if (strncmp(name, game_side[i], strlen(game_side[i])) == 0) {
            return GAME_CORE;
        }
    }
    return -1;
}

void bar_nx_place_thread(const char* name) {
    int core = core_for(name);
    if (core >= 0) {
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    }
    if (strcmp(name, "BAR Preempt") == 0) {
        svcSetThreadPriority(CUR_THREAD_HANDLE, PREEMPT_PRIORITY);
    }
}

void bar_nx_set_thread_priority(int level) {
    // ultramodern::ThreadPriority order: Low, Normal, High, VeryHigh, Critical.
    static const u32 hos_priority[] = {0x3C, 0x3B, 0x30, 0x2D, 0x2C};
    if (level >= 0 && level < (int)(sizeof(hos_priority) / sizeof(hos_priority[0]))) {
        svcSetThreadPriority(CUR_THREAD_HANDLE, hos_priority[level]);
    }
}
