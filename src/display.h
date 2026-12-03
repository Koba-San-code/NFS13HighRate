// DisplayCore: exclusive-fullscreen refresh rate and display refresh detection.
#pragma once
#include "config.h"
#include "patch.h"

namespace display {

// Adds the fullscreen-refresh patch (operand of `fld [0xF8B534]` at 0x4036FB -> our float). Must run before the
// game enumerates display modes (it does: DllMain of the ASI loader runs before WinMain).
void Register(patch::PatchSet& ps, const config::Settings& cfg);
void OnInstalled();

// Per-frame (main thread): watches the display block and the window's monitor, re-queries the refresh on change.
void Poll();
double RefreshHz();      // refresh of the monitor the game is shown on (exact, from QueryDisplayConfig)
int SyncInterval();      // live Present sync interval (0 = vsync off)
bool Fullscreen();        // the game's fullscreen setting
int ExclusiveFullscreen(); // swap chain state: 1 exclusive, 0 windowed, -1 unknown

} // namespace display
