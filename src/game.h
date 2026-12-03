// NFS13.exe 1.5.0.0 (Steam/Origin) — addresses and structure layouts used by the mod.
// All addresses are VAs (image base 0x400000, no ASLR). See docs/TECHNICAL.md.
#pragma once
#include <cstdint>
#include <cstddef>

namespace game {

// ---- image ----
constexpr uintptr_t kImageBase       = 0x400000;
constexpr uint32_t  kEntryPointRva   = 0xDDD830;     // identifies the 1.5.0.0 executable
constexpr uintptr_t kTextBegin       = 0x401000;
constexpr uintptr_t kTextEnd         = 0xF82000;

// ---- globals (pointers) ----
constexpr uintptr_t kGamePtr         = 0x10EC5F0;    // *(Game**)
constexpr uintptr_t kSystemPtr       = 0x10EDACC;    // system module; [+4] = state (= g_Game+0x80)
constexpr uintptr_t kNetPtr          = 0x10EDB58;    // network module
constexpr uintptr_t kDisplayBlock    = 0x10E6D68;    // 0x70 bytes: resolution, refresh, sync interval, hwnd
constexpr uintptr_t kSwapChainPtr    = 0x11ACDE4;    // IDXGISwapChain*
constexpr uintptr_t kModeEnumDone    = 0x10EACA0;    // byte, 1 after display-mode enumeration (0x403830)
constexpr uintptr_t kModeTablePtr    = 0x10EAC8C;    // mode table root

// ---- functions ----
constexpr uintptr_t kPacerCallSite   = 0x46FBE2;     // call FramePacer_Wait (the only call site)
constexpr uintptr_t kFramePacerWait  = 0xAC82B0;     // uint __thiscall(Pacer*, int minT, int maxT, int* outN)
constexpr uintptr_t kGetTime100ns    = 0xAC6C80;     // int64 __cdecl() : timeGetTime-based 100 ns clock of the pacer
constexpr uintptr_t kClockGet        = 0x46EE10;     // Clock* __thiscall(System*)
constexpr uintptr_t kLastTickFlagGetter = 0x897B70;  // bool __thiscall(render*): byte g_Game+0x2DB403 (last tick of frame)
constexpr uintptr_t kAudioMgrUpdate  = 0x4B5410;     // void __thiscall(audioMgr*): per tick, full update when gated in
constexpr uintptr_t kAudioMgrUpdateCall = 0x4BADF8;  // its only call site (in 0x4BAC10)
constexpr uintptr_t kAudioGateCall   = 0x4B542B;     // call 0x897B70 at the gate of the full update (in 0x4B5410)

// ---- g_Game offsets ----
constexpr size_t kGameClockTime      = 0xC0;         // int64, 3 MHz units
constexpr size_t kGameClockFlagD4    = 0xD4;         // byte, "target game time" mode (used by 0x46FB60)
constexpr size_t kGameDt             = 0x10C;        // float, dt of a normal tick
constexpr size_t kGameDt2            = 0x110;        // float, dt of a double tick
constexpr size_t kGameDt2Mult        = 0x114;        // int, ticks per double tick (2)
constexpr size_t kGamePacer          = 0x623AC0;     // FramePacer object
constexpr size_t kGameForceN2        = 0x623B35;     // byte, forces N = 2 after the pacer
constexpr size_t kGameAudioMgr       = 0x2DBD40;     // audio manager (this of 0x4BAC10, per tick)
constexpr size_t kAudioUpdatedPrevTick = 0x12C71;    // byte in the audio manager: full audio update ran on the last gate

// ---- display block (0x10E6D68) offsets ----
constexpr size_t kDispWidth          = 0x0C;
constexpr size_t kDispHeight         = 0x10;
constexpr size_t kDispRefreshNum     = 0x40;
constexpr size_t kDispRefreshDen     = 0x44;
constexpr size_t kDispSyncInterval   = 0x4C;         // live: Present(SyncInterval)
constexpr size_t kDispHwnd           = 0x54;
constexpr size_t kDispFullscreen     = 0x61;         // byte

// ---- settings (config.NFS13Save) = [[*(kSystemPtr)+4]+0xC50] ----
constexpr size_t kSystemStateSettings = 0xC50;
constexpr size_t kSettingsLockTo30    = 0x116;       // bool

// ---- network: online = *(*(*(kNetPtr)+4)+0x6A20) != 0 (same as Net_IsInOnlineGame 0x4C1EC0) ----
constexpr size_t kNetState           = 0x4;
constexpr size_t kNetOnlineField     = 0x6A20;

// ---- traffic (this of TrafficTiming 0x5EFA40) ----
constexpr size_t kTrafficCounter     = 0xA2BDA;      // byte counter in 1/300 s units, heavy update at >= 30

// ---- game clock (Clock_Get result) ----
constexpr size_t kClockDt            = 0x10;
constexpr size_t kClockTimeScale     = 0x14;

// The game's float time constants (dt values recognised by TrafficTiming).
constexpr uint32_t kF_1_25 = 0x3D23D70A;
constexpr uint32_t kF_1_30 = 0x3D088889;
constexpr uint32_t kF_1_50 = 0x3CA3D70A;
constexpr uint32_t kF_1_60 = 0x3C888889;

// 3 MHz game clock: one tick of 1/60 s = 50000 units.
constexpr int64_t kClockHz           = 3000000;
constexpr int64_t kUnits60           = 50000;

#pragma pack(push, 1)
// FramePacer (g_Game+0x623AC0). Layout reconstructed from 0xAC82B0 / 0xAC8220 / 0xAC6C70.
struct Pacer {
    int32_t mode;        // 0x00  0 = always minT, 1 = catch up to maxT and drop the rest, 2 = online, keep debt
    int32_t pad04;
    int64_t last;        // 0x08  time of the previous call (100 ns, timeGetTime based)
    int64_t acc;         // 0x10  accumulated real time (100 ns)
    int64_t tol;         // 0x18  catch-up tolerance (16666 = 1/600 s)
    int64_t period;      // 0x20  tick period (166666 = 1/60 s)
    int32_t lastTicks;   // 0x28  ticks of the previous frame (rewritten by the tick loop 0x4769F0)
    int32_t carry;       // 0x2C  total ticks accounted (starts at -1)
    int32_t extraReq;    // 0x30  requested extra ticks
    uint8_t noAccum;     // 0x34
    uint8_t withinMax;   // 0x35  1 = the frame fitted into maxT
    uint8_t noWait;      // 0x36
    uint8_t pad37;
};
#pragma pack(pop)
static_assert(offsetof(Pacer, last) == 0x08, "Pacer layout");
static_assert(offsetof(Pacer, period) == 0x20, "Pacer layout");
static_assert(offsetof(Pacer, carry) == 0x2C, "Pacer layout");
static_assert(offsetof(Pacer, noWait) == 0x36, "Pacer layout");

using FramePacerWaitFn = int(__fastcall*)(Pacer* self, void* edx, int minT, int maxT, int* outN);
using GetTime100nsFn   = int64_t(__cdecl*)();
using ClockGetFn       = uint8_t*(__fastcall*)(void* system);

template <class T> inline T& at(uintptr_t base, size_t off) { return *reinterpret_cast<T*>(base + off); }
template <class T> inline T& at(const void* base, size_t off) { return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(base) + off); }

inline uintptr_t GameFromPacer(const Pacer* p) { return reinterpret_cast<uintptr_t>(p) - kGamePacer; }

} // namespace game
