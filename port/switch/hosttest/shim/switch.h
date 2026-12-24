// hosttest/shim/switch.h - the slice of libnx that port/switch/platform/ uses, for a Linux host.
// Implemented in hosttest/libnx_host.cpp. Values only need to be consistent within the harness.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef u32 Result;

#define R_SUCCEEDED(res) ((res) == 0)
#define R_FAILED(res) ((res) != 0)

// The system tick, here simply nanoseconds of CLOCK_MONOTONIC.
u64 armGetSystemTick(void);
static inline u64 armTicksToNs(u64 tick) { return tick; }

typedef enum {
    AppletType_None = -2,
    AppletType_Default = -1,
    AppletType_Application = 0,
    AppletType_SystemApplet = 1,
    AppletType_LibraryApplet = 2,
    AppletType_OverlayApplet = 3,
    AppletType_SystemApplication = 4,
} AppletType;
AppletType appletGetAppletType(void);

// Focus and operation mode (platform/main_switch.cpp logs them). The host never loses focus.
typedef enum {
    AppletHookType_OnFocusState = 0,
    AppletHookType_OnOperationMode = 1,
    AppletHookType_OnPerformanceMode = 2,
    AppletHookType_OnExitRequest = 3,
    AppletHookType_OnResume = 4,
} AppletHookType;
typedef void (*AppletHookFn)(AppletHookType hook, void* param);
typedef struct AppletHookCookie {
    struct AppletHookCookie* next;
    AppletHookFn callback;
    void* param;
} AppletHookCookie;
void appletHook(AppletHookCookie* cookie, AppletHookFn callback, void* param);
typedef enum {
    AppletFocusState_InFocus = 1,
    AppletFocusState_OutOfFocus = 2,
    AppletFocusState_Background = 3,
} AppletFocusState;
AppletFocusState appletGetFocusState(void);
typedef enum {
    AppletOperationMode_Handheld = 0,
    AppletOperationMode_Console = 1,
} AppletOperationMode;
AppletOperationMode appletGetOperationMode(void);

Result socketInitializeDefault(void);
void socketExit(void);
int nxlinkStdio(void);

__attribute__((noreturn)) void svcExitProcess(void);
extern u32 __nx_applet_exit_mode;
typedef void (*LoaderReturnFn)(int result_code);
LoaderReturnFn envGetExitFuncPtr(void);
void appletExit(void);

typedef struct {
    char message[0x800];
} ErrorApplicationConfig;
Result errorApplicationCreate(ErrorApplicationConfig* c, const char* dialog_message, const char* fullscreen_message);
Result errorApplicationShow(ErrorApplicationConfig* c);

// ---- HID pads ------------------------------------------------------------------------------------
enum {
    HidNpadButton_A = 1u << 0,
    HidNpadButton_B = 1u << 1,
    HidNpadButton_X = 1u << 2,
    HidNpadButton_Y = 1u << 3,
    HidNpadButton_StickL = 1u << 4,
    HidNpadButton_StickR = 1u << 5,
    HidNpadButton_L = 1u << 6,
    HidNpadButton_R = 1u << 7,
    HidNpadButton_ZL = 1u << 8,
    HidNpadButton_ZR = 1u << 9,
    HidNpadButton_Plus = 1u << 10,
    HidNpadButton_Minus = 1u << 11,
    HidNpadButton_Left = 1u << 12,
    HidNpadButton_Up = 1u << 13,
    HidNpadButton_Right = 1u << 14,
    HidNpadButton_Down = 1u << 15,
};
// The N64 controller's C buttons (libnx: BITL(31) to BITL(34)).
#define HidNpadButton_LagonCLeft (1ull << 31)
#define HidNpadButton_LagonCUp (1ull << 32)
#define HidNpadButton_LagonCRight (1ull << 33)
#define HidNpadButton_LagonCDown (1ull << 34)

typedef enum {
    HidNpadIdType_No1 = 0,
    HidNpadIdType_No2 = 1,
    HidNpadIdType_No3 = 2,
    HidNpadIdType_No4 = 3,
    HidNpadIdType_Handheld = 0x20,
} HidNpadIdType;

#define HidNpadStyleSet_NpadStandard 0x1Fu
typedef enum {
    HidNpadStyleTag_NpadFullKey = 1u << 0,
    HidNpadStyleTag_NpadHandheld = 1u << 1,
    HidNpadStyleTag_NpadJoyDual = 1u << 2,
    HidNpadStyleTag_NpadLagon = 1u << 10,
} HidNpadStyleTag;

typedef struct {
    s32 x;
    s32 y;
} HidAnalogStickState;

typedef enum { HidNpadAttribute_IsConnected = 1u << 0 } HidNpadAttribute;
typedef enum { HidDeviceTypeBits_Lagon = 1u << 16 } HidDeviceTypeBits;
typedef struct {
    u64 sampling_number;
    u64 buttons;
    HidAnalogStickState analog_stick_l;
    HidAnalogStickState analog_stick_r;
    u32 attributes;
    u32 reserved;
} HidNpadCommonState;
typedef HidNpadCommonState HidNpadFullKeyState;
typedef HidNpadCommonState HidNpadSystemExtState;
u32 hidGetNpadStyleSet(HidNpadIdType id);
u32 hidGetNpadDeviceType(HidNpadIdType id);
size_t hidGetNpadStatesFullKey(HidNpadIdType id, HidNpadFullKeyState* states, size_t count);
size_t hidGetNpadStatesSystemExt(HidNpadIdType id, HidNpadSystemExtState* states, size_t count);

typedef struct {
    int id;
    bool connected;
    u32 style;
    u64 buttons;
    HidAnalogStickState sticks[2];
} PadState;

void padConfigureInput(u32 max_players, u32 style_set);
void padInitializeDefault(PadState* pad);
void padInitializeAny(PadState* pad);
void padInitialize(PadState* pad, HidNpadIdType id);
void padUpdate(PadState* pad);
bool padIsConnected(const PadState* pad);
u64 padGetButtons(const PadState* pad);
HidAnalogStickState padGetStickPos(const PadState* pad, unsigned int i);
u32 padGetStyleSet(const PadState* pad);

typedef struct { float x, y, z; } HidVector;
typedef union { u32 type_value; } HidSixAxisSensorHandle;
typedef struct {
    u64 delta_time;
    u64 sampling_number;
    HidVector acceleration;
    HidVector angular_velocity;
} HidSixAxisSensorState;
Result hidGetSixAxisSensorHandles(HidSixAxisSensorHandle* handles, s32 total_handles, HidNpadIdType id, HidNpadStyleTag style);
Result hidStartSixAxisSensor(HidSixAxisSensorHandle handle);
size_t hidGetSixAxisSensorStates(HidSixAxisSensorHandle handle, HidSixAxisSensorState* states, size_t count);

typedef union { u32 type_value; } HidVibrationDeviceHandle;
typedef struct { float amp_low, freq_low, amp_high, freq_high; } HidVibrationValue;
Result hidInitializeVibrationDevices(HidVibrationDeviceHandle* handles, s32 total_handles, HidNpadIdType id, HidNpadStyleTag style);
Result hidSendVibrationValues(const HidVibrationDeviceHandle* handles, const HidVibrationValue* values, s32 count);
enum { HidVibrationDeviceType_LinearResonantActuator = 1, HidVibrationDeviceType_GcErm = 2 };
typedef struct { u32 type, position; } HidVibrationDeviceInfo;
Result hidGetVibrationDeviceInfo(HidVibrationDeviceHandle handle, HidVibrationDeviceInfo* out);
typedef enum { HidVibrationGcErmCommand_Stop = 0, HidVibrationGcErmCommand_Start = 1 } HidVibrationGcErmCommand;
Result hidSendVibrationGcErmCommand(HidVibrationDeviceHandle handle, HidVibrationGcErmCommand cmd);
// Commands sent without a libnx function: only hid's are.
typedef struct Service Service;
Service* hidGetServiceSession(void);
u64 appletGetAppletResourceUserId(void);
Result host_hid_command(u32 id, const void* in, size_t size);
#define serviceDispatchIn(service, id, in, ...) ((void)(service), host_hid_command((id), &(in), sizeof(in)))

// ---- clkrst ----------------------------------------------------------------------------------------
typedef enum {
    PcvModuleId_CpuBus = 0x40000001,
    PcvModuleId_GPU = 0x40000002,
} PcvModuleId;
typedef enum { PcvClockRatesListType_Discrete = 1 } PcvClockRatesListType;

typedef struct {
    int module;
} ClkrstSession;

Result clkrstInitialize(void);
void clkrstExit(void);
Result clkrstOpenSession(ClkrstSession* session_out, PcvModuleId module_id, u32 unk);
void clkrstCloseSession(ClkrstSession* session);
Result clkrstSetClockRate(ClkrstSession* session, u32 hz);
Result clkrstGetClockRate(ClkrstSession* session, u32* out_hz);
Result clkrstGetPossibleClockRates(ClkrstSession* session, u32* rates, s32 max_count, PcvClockRatesListType* out_type, s32* out_count);

// ---- What clocks_switch.cpp reads the load with ----------------------------------------------------
#define CUR_THREAD_HANDLE 0xFFFF8000u
#define INVALID_HANDLE 0u
typedef enum { InfoType_IdleTickCount = 10 } InfoType;
typedef enum { SplConfigItem_HardwareType = 5 } SplConfigItem;
Result svcSetThreadCoreMask(u32 handle, s32 preferred_core, u32 affinity_mask);
Result svcSetThreadPriority(u32 handle, u32 priority);
Result svcGetInfo(u64* out, u32 id0, u32 handle, u64 id1);
u64 svcGetSystemTick(void);
Result splInitialize(void);
void splExit(void);
Result splGetConfig(SplConfigItem item, u64* out);
Result nvInitialize(void);
void nvExit(void);
Result nvOpen(u32* fd, const char* path);
Result nvClose(u32 fd);
Result nvIoctl(u32 fd, u32 request, void* argp);

// ---- What the updater uses (network_host.cpp) --------------------------------------------------------
#define R_DESCRIPTION(res) (((res) >> 9) & 0x1FFF)
#define MAKERESULT(module, description) ((((module) & 0x1FF)) | ((description) & 0x1FFF) << 9)
typedef enum { NifmServiceType_User = 0 } NifmServiceType;
typedef enum { NifmInternetConnectionType_WiFi = 1 } NifmInternetConnectionType;
typedef enum { NifmInternetConnectionStatus_ConnectingUnknown1 = 0, NifmInternetConnectionStatus_Connected = 4 } NifmInternetConnectionStatus;
Result nifmInitialize(NifmServiceType type);
void nifmExit(void);
Result nifmGetInternetConnectionStatus(NifmInternetConnectionType* type, u32* strength, NifmInternetConnectionStatus* status);

typedef enum { SslVersion_TlsV12 = 1u << 5 } SslVersion;
typedef enum { SslCertificateFormat_Pem = 1 } SslCertificateFormat;
typedef enum { SslOptionType_DoNotCloseSocket = 0 } SslOptionType;
typedef enum { SslVerifyOption_PeerCa = 1u << 0, SslVerifyOption_HostName = 1u << 1 } SslVerifyOption;
typedef enum { SslIoMode_NonBlocking = 2 } SslIoMode;
typedef struct { void* made; } SslContext;
typedef struct { void* made; } SslConnection;
Result sslInitialize(u32 num_sessions);
void sslExit(void);
Result sslCreateContext(SslContext* c, u32 version);
void sslContextClose(SslContext* c);
Result sslContextImportServerPki(SslContext* c, const void* buffer, u32 size, SslCertificateFormat format, u64* id);
Result sslContextCreateConnection(SslContext* c, SslConnection* conn);
void sslConnectionClose(SslConnection* c);
Result sslConnectionSetOption(SslConnection* c, SslOptionType option, bool flag);
int socketSslConnectionSetSocketDescriptor(SslConnection* c, int sockfd);
Result sslConnectionSetHostName(SslConnection* c, const char* str, u32 size);
Result sslConnectionSetVerifyOption(SslConnection* c, u32 option);
Result sslConnectionSetIoMode(SslConnection* c, SslIoMode mode);
Result sslConnectionDoHandshake(SslConnection* c, u32* out_size, u32* total_certs, void* buffer, u32 size);
Result sslConnectionRead(SslConnection* c, void* buffer, u32 size, u32* out_size);
Result sslConnectionWrite(SslConnection* c, const void* buffer, u32 size, u32* out_size);

#define SHA256_HASH_SIZE 0x20
typedef struct { u64 state[32]; } Sha256Context;
void sha256ContextCreate(Sha256Context* out);
void sha256ContextUpdate(Sha256Context* ctx, const void* src, size_t size);
void sha256ContextGetHash(Sha256Context* ctx, void* dst);

bool envHasNextLoad(void);
Result envSetNextLoad(const char* path, const char* argv);

#ifdef __cplusplus
}
#endif
