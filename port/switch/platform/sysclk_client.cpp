// platform/sysclk_client.cpp - asks sys-clk (https://github.com/retronx-team/sys-clk) whether it sets this title's clocks.
//
// Its IPC, API version 4 (sys-clk 2): GetApiVersion = 0, GetCurrentContext = 2, GetProfiles = 5. Only read from.
#include <cstdio>
#include <cstring>

#include <switch.h>

#include "sysclk_client.h"

namespace {
    constexpr u32 kApiVersion = 4;
    enum Profile { kHandheld, kCharging, kChargingUsb, kChargingOfficial, kDocked, kProfiles };
    enum { kCpu, kGpu, kMem, kModules };

    struct Context {
        u8 enabled;
        u64 application;
        u32 profile;
        u32 hz[kModules], real_hz[kModules], override_hz[kModules];
        u8 rest[64];        // temperatures, power and load, which other versions have more of
    };
    struct Profiles { u32 mhz[kProfiles][kModules]; };

    Service g_service;
    bool g_open = false;

    // smGetService() waits for a service that is not there. As sys-clk's own client does: only when it is not
    // there can its name be registered.
    bool running() {
        Handle handle;
        const SmServiceName name = smEncodeName("sys:clk");
        if (R_FAILED(smRegisterService(&handle, name, false, 1))) return true;
        svcCloseHandle(handle);
        smUnregisterService(name);
        return false;
    }
}

void bar::nx::sysclk_connect() {
    if (g_open || !running()) return;
    const Result rc = smGetService(&g_service, "sys:clk");
    if (R_FAILED(rc)) {
        std::printf("[bar-nx] clocks: sys-clk is there but does not answer (0x%x)\n", rc);
        return;
    }
    u32 version = 0;
    serviceDispatchOut(&g_service, 0, version);
    std::printf("[bar-nx] clocks: sys-clk is running, API version %u\n", version);
    if (version != kApiVersion) {
        std::printf("[bar-nx] clocks: a version not known here: it has the clocks\n");
    }
    g_open = true;
}

bar::nx::SysClk bar::nx::sysclk_ask() {
    if (!g_open) return {};
    u32 version = 0;
    if (R_FAILED(serviceDispatchOut(&g_service, 0, version))) {     // stopped meanwhile
        serviceClose(&g_service);
        g_open = false;
        return {};
    }
    if (version != kApiVersion) return {true, true};
    Context context;
    std::memset(&context, 0, sizeof(context));
    if (R_FAILED(serviceDispatchOut(&g_service, 2, context)) || context.enabled > 1 || context.profile >= kProfiles) return {true, true};
    if (context.enabled == 0) return {};
    Profiles set;
    std::memset(&set, 0, sizeof(set));
    if (R_FAILED(serviceDispatchInOut(&g_service, 5, context.application, set))) return {true, true};
    // What is not set for a kind of charging is taken from the more general one.
    const auto sets = [&](int module) {
        if (context.override_hz[module] != 0 || set.mhz[context.profile][module] != 0) return true;
        const u32 p = context.profile;
        if ((p == kChargingUsb || p == kChargingOfficial) && set.mhz[kCharging][module] != 0) return true;
        return p != kDocked && set.mhz[kHandheld][module] != 0;
    };
    return {sets(kCpu), sets(kGpu)};
}
