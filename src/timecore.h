// TimeCore: replacement for the call of FramePacer_Wait (0xAC82B0) at 0x46FBE2.
// Same contract as the original: returns the number of ticks for this frame, writes the desired (unclamped)
// count to *outN, updates pacer+0x35; additionally sets the tick dt (g_Game+0x10C/+0x110).
#pragma once
#include <cstdint>
#include "config.h"
#include "patch.h"

namespace timecore {

enum class Mode : uint32_t { Passthrough = 0, Fixed = 1, DisplayLocked = 2, Variable = 3 };

// Passthrough reasons (bit mask, telemetry/log)
enum : uint32_t {
    kReasonDisabled   = 1u << 0,
    kReasonOnline     = 1u << 1,   // Net online flag or pacer mode 2
    kReasonLockTo30   = 1u << 2,
    kReasonMinTicks   = 1u << 3,   // minT != 1 (game requested something special)
    kReasonForceN2    = 1u << 4,   // g_Game+0x623B35
    kReasonDebug      = 1u << 5,   // forced by A/B command
    kReasonRate60     = 1u << 6,   // effective rate is exactly 60 Hz with Fixed mode -> original pacer
};

void Register(patch::PatchSet& ps, const config::Settings& cfg);
void OnInstalled();   // after the patches are in place

} // namespace timecore
