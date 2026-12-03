// Diag: log file and the telemetry block that external test scripts read.
#pragma once
#include <cstdint>

namespace diag {

void Open(const wchar_t* path, bool enabled);
void Log(const char* fmt, ...);
void Flush();

// Telemetry is exported from the .asi (symbol "NFS13HighRate_Telemetry") so test scripts can locate it in the
// game's memory. Fields marked [in] are commands; the mod honours them only with Debug=1 and offline.
struct Telemetry {
    char     magic[8];            // "N13HRTEL"
    uint32_t version;             // layout version
    uint32_t active;              // 1 = mod patches installed
    // frame state (written by TimeCore every frame)
    volatile uint64_t frames;     // number of TimeCore::Wait calls
    volatile int64_t  lastQpc;    // QPC at the end of the last Wait
    int64_t  qpf;
    volatile uint32_t mode;       // effective mode, see timecore.h Mode
    volatile uint32_t lastN;      // ticks of the last frame
    volatile float    dt;         // current tick dt (s)
    volatile float    targetHz;   // current tick rate
    volatile float    displayHz;  // detected display refresh
    volatile uint32_t passthroughReason; // bit mask, see timecore.h
    volatile uint64_t ticks;      // total ticks issued by TimeCore
    volatile uint64_t transitions;// mode transitions
    volatile int64_t  gameClock;  // g_Game+0xC0 at the last Wait (3 MHz units)
    // commands
    volatile int32_t  cmdHz;      // [in] >0: override tick rate (Hz) for A/B; 0: config
    volatile int32_t  cmdPass;    // [in] 1: force Passthrough
    volatile int32_t  cmdLogStats;// [in] 1: write a stats line now (reset by the mod)
    volatile uint32_t trafficSteps;  // TrafficTiming counter steps (one per tick while traffic runs)
    volatile uint32_t trafficHeavy;  // times the 10 Hz "heavy update" became due
    volatile int32_t  cmdTicksPerFrame; // [in] >1: Fixed mode issues this many ticks per frame (dev experiments)
    volatile uint32_t audioUpdates;     // frames on which AudioFix allowed the full audio update
    volatile int32_t  cmdAudioFix;      // [in] dev (Debug=1): 0 = default, 1 = AudioFix acts as off
    uint32_t reserved[3];
};

extern "C" __declspec(dllexport) Telemetry NFS13HighRate_Telemetry; // declaration (linkage spec implies extern)
inline Telemetry& T() { return NFS13HighRate_Telemetry; }

} // namespace diag
