// Config: NFS13HighRate.ini next to the .asi.
#pragma once
#include <string>

namespace config {

enum class ModeSel { Auto, Fixed, DisplayLocked, Variable };

struct Settings {
    bool    enabled = true;
    double  targetHz = 0;          // 0 = auto (display refresh)
    ModeSel mode = ModeSel::Auto;
    double  maxHz = 0;             // Variable mode cap, 0 = TargetHz/none
    // [Display]
    int     fullscreenRefresh = -1; // -1 = auto (desktop), 0 = game default (60), N = Hz
    // [Fixes]
    bool    traffic = true;
    bool    cameraSmoothing = true;
    bool    vehicleSmoothing = true;
    bool    trafficSmoothing = true;
    bool    racerSmoothing = true;
    bool    unknownSmoothing = false;
    bool    motionBlurMatch60 = false;
    bool    cameraShake = true;    // impact / speed camera shake at the 60 fps pace
    bool    audioRate = true;      // audio update at the original 60 per second (engine sound at > 94 fps)
    // [Debug]
    bool    log = true;
    bool    debug = false;
    int     abKey = 0x7A;          // VK_F11
    double  statsInterval = 10.0;  // seconds
    bool    guardSelfTest = false; // [Debug] GuardSelfTest=1: inject a wrong signature (tests all-or-nothing)
};

// Reads the ini (missing file/keys -> defaults). Returns a human-readable summary for the log.
Settings Load(const std::wstring& iniPath, std::string& summary);

} // namespace config
