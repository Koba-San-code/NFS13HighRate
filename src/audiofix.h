// AudioFix: keeps the game's audio update at the rate it was designed for.
//
// The audio manager (g_Game+0x2DBD40) is updated every tick (0x4BAC10 -> 0x4B5410). Its "full" update (sound objects ->
// command stream for the EAAudioCore mixer thread) runs on the last tick of every rendered frame (byte g_Game+0x2DB403,
// getter 0x897B70) and, in frames with several ticks, at least every other tick (byte am+0x12C71). At 60 fps that is 60
// updates per second. Above ~94 per second (measured: 90 fps fine, 100 fps broken) the engine sound stops following the
// RPM (the pitch freezes, then jumps) and skid sounds drop out.
//
// In our modes: the full update runs on the last tick of a frame once >= 1/60 s of game time has passed (60 per
// second on average); every tick stays an "audio tick" for the rest of the game (the 6 other gates of the audio
// manager return true and am+0x12C71 stays 1, as at 60 fps with one tick per frame) -- vehicles compute their audible
// RPM from per-tick modifier lists that are only filled on audio ticks. At 60 Hz this is bit-identical to the
// original; in Passthrough nothing changes. Details: docs/TECHNICAL.md.
#pragma once
#include <cstdint>
#include "config.h"
#include "patch.h"

namespace audiofix {

void Register(patch::PatchSet& ps, const config::Settings& cfg);

// Called by TimeCore once per frame, after it decided the ticks of the next game update.
// active = one of our modes (not Passthrough); ticks/units = ticks of the next update and their length (3 MHz).
void OnFrame(uintptr_t game, bool active, int ticks, int64_t units);

} // namespace audiofix
