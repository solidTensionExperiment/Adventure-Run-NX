// installer/launcher/launcher.c - the program behind the icon on the HOME menu.
//
// It maps the game's .nro from the SD card into its own process and jumps into it, giving it the environment that libnx
// expects of a homebrew loader (https://switchbrew.org/wiki/Homebrew_ABI). The game stays an ordinary .nro: hbmenu starts
// the same file, and an update only has to replace it. As an application this process has all of the console's memory.
//
// When the game asks for another .nro (its restart after an update), that one is started; otherwise the process ends.
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#ifndef GAME
#define GAME "sdmc:/switch/adventurerunnx/BeetleAdventureRacing.nro"
#endif
#define PAGE_UP(x) (((x) + 0xFFFul) & ~0xFFFul)

// Which system calls launcher.json allows, for libnx's envIsSyscallHinted().
#define HINT_LOW 0xFFFFFFFFFFFFFFFFul
#define HINT_HIGH (0xFFFFul | 0xFul << 16 | 1ul << 47 | 0x3Ful << 51)

// trampoline.s
extern u64 launcher_stack_top, launcher_nro;
void NX_NORETURN launcher_jump(const ConfigEntry* entries, u64 main_thread, u64 entry);
void NX_NORETURN launcher_returned(int rc);

extern u32 __nx_applet_exit_mode;
u32 __nx_applet_type = AppletType_None;     // the game's own libnx talks to the applet service
u32 __nx_fs_num_sessions = 1;

static u8 g_own_heap[0x20000] __attribute__((aligned(0x1000)));
static char g_path[512] = GAME, g_argv[2048] = "\"" GAME "\"", g_next_path[512], g_next_argv[2048];
static u8 *g_heap, *g_mapped;
static size_t g_heap_size;
static struct { size_t at, size; } g_parts[3];      // code, constants, variables
static Handle g_process = INVALID_HANDLE;
static u32 g_version;
static u8 g_own_tls[0x100];
static AccountUid g_user;

void __libnx_initheap(void) {
    extern char *fake_heap_start, *fake_heap_end;
    fake_heap_start = (char*)g_own_heap;
    fake_heap_end = (char*)g_own_heap + sizeof(g_own_heap);
}
void __appInit(void) {}
void __appExit(void) {}

// To the HOME menu, as an application should leave: by asking for it. With a message first when something is wrong.
static void NX_NORETURN leave(const char* message, Result rc) {
    __nx_applet_type = AppletType_Application;
    if (R_SUCCEEDED(smInitialize()) && R_SUCCEEDED(appletInitialize())) {
        if (message != NULL) {
            static ErrorApplicationConfig dialog;
            if (R_SUCCEEDED(errorApplicationCreate(&dialog, message, message))) {
                errorApplicationSetNumber(&dialog, rc);
                errorApplicationShow(&dialog);
            }
        }
        __nx_applet_exit_mode = 1;
        appletExit();
        LoaderReturnFn end = envGetExitFuncPtr();
        if (end != NULL) end(0);
    }
    svcExitProcess();
    __builtin_unreachable();
}

// Mapping code needs a real handle to this process, and the kernel only makes one when a handle is sent: so it is sent to
// a thread of our own.
static void receive_process(void* session_ptr) {
    Handle session = (Handle)(uintptr_t)session_ptr;
    void* const base = armGetTls();
    hipcMakeRequestInline(base);
    s32 index = 0;
    if (R_SUCCEEDED(svcReplyAndReceive(&index, &session, 1, INVALID_HANDLE, UINT64_MAX))) {
        const HipcParsedRequest request = hipcParseRequest(base);
        if (request.meta.num_copy_handles == 1) g_process = request.data.copy_handles[0];
    }
    svcCloseHandle(session);
}

static Result own_process_handle(void) {
    static u8 stack[0x4000] __attribute__((aligned(0x1000)));
    Handle server = INVALID_HANDLE, client = INVALID_HANDLE;
    Thread thread;
    Result rc = svcCreateSession(&server, &client, 0, 0);
    if (R_FAILED(rc)) return rc;
    rc = threadCreate(&thread, receive_process, (void*)(uintptr_t)server, stack, sizeof(stack), 0x20, 0);
    if (R_SUCCEEDED(rc)) rc = threadStart(&thread);
    if (R_FAILED(rc)) return rc;
    hipcMakeRequestInline(armGetTls(), .num_copy_handles = 1).copy_handles[0] = CUR_PROCESS_HANDLE;
    svcSendSyncRequest(client);     // fails: the other side closes the session instead of answering
    svcCloseHandle(client);
    threadWaitForExit(&thread);
    threadClose(&thread);
    return g_process != INVALID_HANDLE ? 0 : MAKERESULT(Module_Libnx, LibnxError_NotFound);
}

static Result system_version(void) {
    Result rc = setsysInitialize();
    if (R_FAILED(rc)) return rc;
    SetSysFirmwareVersion version;
    rc = setsysGetFirmwareVersion(&version);
    if (R_SUCCEEDED(rc)) {
        g_version = MAKEHOSVERSION(version.major, version.minor, version.micro);
        hosversionSet(g_version);
    }
    setsysExit();
    return rc;
}

static Result take_heap(void) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    if (total <= used + 0x400000) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    g_heap_size = (total - used - 0x200000) & ~0x1FFFFFul;
    return svcSetHeapSize((void**)&g_heap, g_heap_size);
}

// The whole file at the start of the heap; `total` with the memory it wants after itself (.bss), in pages.
static Result read_nro(const char* path, NroHeader* header, size_t* total) {
    static char fs_path[FS_MAX_PATH];
    if (strncmp(path, "sdmc:/", 6) != 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    strncpy(fs_path, path + 5, sizeof(fs_path) - 1);
    FsFileSystem sd;
    FsFile file;
    Result rc = fsOpenSdCardFileSystem(&sd);
    if (R_FAILED(rc)) return rc;
    rc = fsFsOpenFile(&sd, fs_path, FsOpenMode_Read, &file);
    if (R_SUCCEEDED(rc)) {
        u64 got = 0;
        rc = fsFileRead(&file, sizeof(NroStart), header, sizeof(*header), FsReadOption_None, &got);
        const u64 needs = PAGE_UP((u64)header->size + header->bss_size);
        if (R_SUCCEEDED(rc)) {
            const NroSegment* const s = header->segments;
            if (got != sizeof(*header) || header->magic != NROHEADER_MAGIC || (header->size & 0xFFF) != 0 || needs + 0x1000000 > g_heap_size ||
                s[0].file_off != 0 || s[1].file_off != s[0].size || s[2].file_off != s[1].file_off + s[1].size ||
                (u64)s[2].file_off + s[2].size != header->size || ((s[0].size | s[1].size) & 0xFFF) != 0) {
                rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
            }
        }
        if (R_SUCCEEDED(rc)) rc = fsFileRead(&file, 0, g_heap, header->size, FsReadOption_None, &got);
        if (R_SUCCEEDED(rc) && got != header->size) rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
        if (R_SUCCEEDED(rc)) {
            memset(g_heap + header->size, 0, needs - header->size);
            armDCacheFlush(g_heap, needs);
            *total = needs;
        }
        fsFileClose(&file);
    }
    fsFsClose(&sd);
    return rc;
}

static Result map_nro(const NroHeader* header, size_t total) {
    Result rc;
    int tries = 0;
    do {        // anywhere: the kernel says whether it is free and allowed
        g_mapped = (u8*)(randomGet64() & 0x7FFFFFF000ul);
        rc = svcMapProcessCodeMemory(g_process, (u64)g_mapped, (u64)g_heap, total);
    } while (R_FAILED(rc) && ++tries < 4096);
    if (R_FAILED(rc)) return rc;
    static const u32 allowed[3] = {Perm_Rx, Perm_R, Perm_Rw};
    for (int i = 0; i < 3 && R_SUCCEEDED(rc); i++) {
        g_parts[i].at = header->segments[i].file_off;
        g_parts[i].size = i < 2 ? header->segments[i].size : total - g_parts[i].at;
        rc = svcSetProcessMemoryPermission(g_process, (u64)g_mapped + g_parts[i].at, g_parts[i].size, allowed[i]);
    }
    return rc;
}

// One part at a time: the kernel wants the same permissions all over what it unmaps.
static Result unmap_nro(void) {
    Result rc = 0;
    for (int i = 0; i < 3 && R_SUCCEEDED(rc); i++) {
        rc = svcUnmapProcessCodeMemory(g_process, (u64)g_mapped + g_parts[i].at, (u64)g_heap + g_parts[i].at, g_parts[i].size);
    }
    return rc;
}

static void NX_NORETURN run(void) {
    static NroHeader header;
    static ConfigEntry entries[16];
    size_t total = 0;
    Result rc = smInitialize();
    if (R_SUCCEEDED(rc)) rc = fsInitialize();
    if (R_SUCCEEDED(rc)) rc = read_nro(g_path, &header, &total);
    fsExit();
    smExit();
    if (R_FAILED(rc)) {
        leave("The game is not where the installer put it:\n" GAME "\n\nRun the Adventure Run NX installer again.", rc);
    }
    rc = map_nro(&header, total);
    if (R_FAILED(rc)) leave("The game cannot be loaded into memory.", rc);

    g_next_path[0] = g_next_argv[0] = 0;
    static const char info[] = "Adventure Run NX launcher";
    u64 seed[2] = {randomGet64(), randomGet64()};
    const ConfigEntry list[] = {
        {EntryType_MainThreadHandle, 0, {envGetMainThreadHandle(), 0}},
        {EntryType_ProcessHandle, 0, {g_process, 0}},
        {EntryType_AppletType, 0, {AppletType_Application, 0}},
        {EntryType_OverrideHeap, EntryFlag_IsMandatory, {(u64)g_heap + total, g_heap_size - total}},
        {EntryType_Argv, 0, {0, (u64)g_argv}},
        {EntryType_NextLoadPath, 0, {(u64)g_next_path, (u64)g_next_argv}},
        {EntryType_LastLoadResult, 0, {0, 0}},
        {EntryType_SyscallAvailableHint, 0, {HINT_LOW, HINT_HIGH}},
        {EntryType_SyscallAvailableHint2, 0, {0, 0}},
        {EntryType_RandomSeed, 0, {seed[0], seed[1]}},
        {EntryType_UserIdStorage, 0, {(u64)&g_user, 0}},
        {EntryType_HosVersion, 0, {g_version, 0x41544d4f53504852ul}},       // "ATMOSPHR": nothing else starts this title
        {EntryType_EndOfList, 0, {(u64)info, sizeof(info) - 1}},
    };
    _Static_assert(sizeof(list) <= sizeof(entries), "entries");
    memcpy(entries, list, sizeof(list));
    memcpy(g_own_tls, (u8*)armGetTls() + 0x100, sizeof(g_own_tls));         // libnx's thread data, which the game's libnx replaces
    memset((u8*)armGetTls() + 0x100, 0, 0x100);
    launcher_nro = (u64)g_mapped;
    launcher_jump(entries, UINT64_MAX, (u64)g_mapped);
}

// From trampoline.s, on a fresh stack, when the .nro has ended.
void NX_NORETURN launcher_returned(int rc) {
    (void)rc;
    memcpy((u8*)armGetTls() + 0x100, g_own_tls, sizeof(g_own_tls));
    launcher_nro = 0;
    if (g_next_path[0] == 0) leave(NULL, 0);
    const Result unmapped = unmap_nro();
    if (R_FAILED(unmapped)) leave("The game cannot be started again. Start it from the HOME menu.", unmapped);
    memcpy(g_path, g_next_path, sizeof(g_path));
    memcpy(g_argv, g_next_argv, sizeof(g_argv));
    g_path[sizeof(g_path) - 1] = g_argv[sizeof(g_argv) - 1] = 0;
    run();
}

int main(void) {
    launcher_stack_top = ((u64)__builtin_frame_address(0) - 0x100) & ~0xFul;
    Result rc = smInitialize();
    if (R_SUCCEEDED(rc)) rc = system_version();
    smExit();
    if (R_SUCCEEDED(rc)) rc = own_process_handle();
    if (R_SUCCEEDED(rc)) rc = take_heap();
    if (R_FAILED(rc)) leave("The launcher cannot start.", rc);
    run();
}
