// RateFix: makes the few "per tick" constants of the game rate-independent.
//  * smoothing coefficients K (x += (target - x) * K, once per tick) -> K' = 1 - (1 - K)^(dt*60)
//  * TrafficTiming's 10 Hz counter, which only advanced for dt in {1/25, 1/30, 1/50, 1/60}
//  * camera shake stepped "per call" without dt (0x5CD040 / 0x5E06C0 decays, 0x5DFE90 generator), CameraShake
//  * (option) motion blur length "as at 60 fps"
// At dt = 1/60 every replacement is bit-identical to the original (parity principle).
#pragma once
#include <cstdint>
#include "config.h"
#include "patch.h"

namespace ratefix {

// Adds the patches enabled in `cfg` to `ps`. Must be called once before PatchSet::Apply.
void Register(patch::PatchSet& ps, const config::Settings& cfg);

// Called by TimeCore once per frame (main thread, between frames) with the current tick length in 3 MHz units
// (50000 = 1/60 s). Cheap when nothing changed.
void Update(int64_t dtUnits);

// Log the table of patched constants (after Apply).
void LogTable();

} // namespace ratefix
