// platform/crash_switch.c - libnx user exception handler.
//
// On a crash, writes the faulting context to the log (sdmc:/switch/BeetleAdventureRacing/bar.log, or
// nxlink) as offsets from the start of the executable, which are ELF addresses:
//   aarch64-none-elf-addr2line -fCe BeetleAdventureRacing.elf <offset>
// The build keeps frame pointers, so the frame list below is a usable backtrace.
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0).
#include <stdalign.h>
#include <stdio.h>
#include <unistd.h>

#include <switch.h>

#define MAX_FRAMES 32
#define STACK_SCAN_LIMIT (8u * 1024 * 1024)

alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

void bar_nx_log_crash(void);   // platform/log_switch.cpp

static u64 module_base(void) {
    MemoryInfo info;
    u32 page_info;
    if (R_FAILED(svcQueryMemory(&info, &page_info, (u64)(uintptr_t)&module_base))) {
        return 0;
    }
    return info.addr;
}

static u64 module_offset(u64 address) {
    return address - module_base();
}

static void print_backtrace(const ThreadExceptionDump* ctx) {
    u64 fp = ctx->fp.x;
    const u64 sp = ctx->sp.x;
    for (int i = 0; i < MAX_FRAMES; i++) {
        if (fp == 0 || (fp & 0xF) != 0 || fp < sp || fp - sp > STACK_SCAN_LIMIT) {
            break;
        }
        const u64* record = (const u64*)(uintptr_t)fp;
        printf("[bar-nx] frame %02d lr=0x%010lx\n", i, module_offset(record[1]));
        fp = record[0];
    }
}

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    printf("\n[bar-nx] CRASH desc=0x%x esr=0x%x far=0x%lx\n", ctx->error_desc, ctx->esr, ctx->far.x);
    printf("[bar-nx] pc=0x%010lx lr=0x%010lx (offsets in the .elf) sp=0x%lx fp=0x%lx\n",
           module_offset(ctx->pc.x), module_offset(ctx->lr.x), ctx->sp.x, ctx->fp.x);
    for (int i = 0; i < 29; i++) {
        printf("%sx%02d=%016lx%s", (i % 4 == 0) ? "[bar-nx] " : "", i, ctx->cpu_gprs[i].x,
               (i % 4 == 3 || i == 28) ? "\n" : " ");
    }
    print_backtrace(ctx);
    fflush(stdout);
    bar_nx_log_crash();
    fsync(fileno(stdout));
    // Time for nxlink's socket to drain before the process ends.
    svcSleepThread(2000000000ULL);
    svcExitProcess();
}
