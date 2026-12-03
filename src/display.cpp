#include "display.h"
#include "diag.h"
#include "game.h"
#include <windows.h>
#include <dxgi.h>
#include <cstring>
#include <vector>

namespace display {

static float g_refreshTarget = 60.0f;   // read by the patched `fld` in the mode enumeration (0x4036FB)
static bool  g_refreshPatched = false;

static double g_hz = 0;                 // detected refresh of the game's monitor
static HMONITOR g_monitor = nullptr;
static uint32_t g_sig[6] = {};          // last display block state
static int64_t g_requery[3] = {};       // QPC times of pending re-queries
static uint32_t g_pollCount = 0;
static int g_exclusive = -1;            // swap chain fullscreen state (-1 unknown)

static double QueryRefresh(HMONITOR mon, const char** how) {
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) { *how = "none"; return 0; }

    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) == ERROR_SUCCESS && np && nm) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) == ERROR_SUCCESS) {
            for (UINT32 i = 0; i < np; ++i) {
                const auto& path = paths[i];
                DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
                src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                src.header.size = sizeof(src);
                src.header.adapterId = path.sourceInfo.adapterId;
                src.header.id = path.sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
                if (lstrcmpiW(src.viewGdiDeviceName, mi.szDevice) != 0) continue;
                UINT32 idx = path.targetInfo.modeInfoIdx;
                if (idx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID && idx < nm &&
                    modes[idx].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
                    const auto& v = modes[idx].targetMode.targetVideoSignalInfo.vSyncFreq;
                    if (v.Denominator && v.Numerator) { *how = "vSyncFreq"; return double(v.Numerator) / v.Denominator; }
                }
                const auto& r = path.targetInfo.refreshRate;
                if (r.Denominator && r.Numerator) { *how = "path"; return double(r.Numerator) / r.Denominator; }
            }
        }
    }
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
        *how = "EnumDisplaySettings";
        return double(dm.dmDisplayFrequency);
    }
    *how = "none";
    return 0;
}

static HWND GameHwnd() { return game::at<HWND>(game::kDisplayBlock, game::kDispHwnd); }

static void Requery(const char* why) {
    HWND h = GameHwnd();
    HMONITOR mon = MonitorFromWindow(h && IsWindow(h) ? h : GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    const char* howA = "";
    double hz = QueryRefresh(mon, &howA);
    if (hz < 20 || hz > 1000) hz = 0;
    g_monitor = mon;
    if (hz != g_hz) {
        diag::Log("display: %.4f Hz (%s, %s; fullscreen %d, %ux%u, game refresh %u/%u)", hz, howA, why,
                  int(Fullscreen()), g_sig[1], g_sig[2], g_sig[3], g_sig[4]);
        g_hz = hz;
    }
}

void Register(patch::PatchSet& ps, const config::Settings& cfg) {
    int hz = cfg.fullscreenRefresh;
    if (hz < 0) {
        DEVMODEW dm = {};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(nullptr, ENUM_REGISTRY_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            hz = int(dm.dmDisplayFrequency);
        else if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            hz = int(dm.dmDisplayFrequency);
        else
            hz = 0;
    }
    if (hz <= 0) {
        diag::Log("display: fullscreen refresh left to the game (60 Hz)");
        return;
    }
    g_refreshTarget = float(hz);
    g_refreshPatched = true;
    ps.AddOperand("FullscreenRefresh", 0x4036FB, patch::Bytes("D9 05 34 B5 F8 00 D9 C0"), 2, &g_refreshTarget);
}

void OnInstalled() {
    if (!g_refreshPatched) return;
    bool late = game::at<uint8_t>(game::kModeEnumDone, 0) != 0;
    diag::Log("display: fullscreen mode enumeration prefers %.0f Hz%s", g_refreshTarget,
              late ? " -- WARNING: enumeration already finished before the mod loaded, fullscreen stays at the "
                     "game's choice until restart" : "");
}

int ExclusiveFullscreen() { return g_exclusive; }

bool Fullscreen() { return game::at<uint8_t>(game::kDisplayBlock, game::kDispFullscreen) != 0; }

int SyncInterval() { return int(game::at<uint32_t>(game::kDisplayBlock, game::kDispSyncInterval)); }

double RefreshHz() { return g_hz; }

void Poll() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint32_t sig[6] = {
        uint32_t(game::at<uint8_t>(game::kDisplayBlock, game::kDispFullscreen)),
        game::at<uint32_t>(game::kDisplayBlock, game::kDispWidth),
        game::at<uint32_t>(game::kDisplayBlock, game::kDispHeight),
        game::at<uint32_t>(game::kDisplayBlock, game::kDispRefreshNum),
        game::at<uint32_t>(game::kDisplayBlock, game::kDispRefreshDen),
        uint32_t(reinterpret_cast<uintptr_t>(GameHwnd())),
    };
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (memcmp(sig, g_sig, sizeof(sig)) != 0 || g_hz == 0 && g_requery[0] == 0) {
        memcpy(g_sig, sig, sizeof(sig));
        // the mode switch takes a moment: query now and again after 1 s and 3 s
        g_requery[0] = now.QuadPart;
        g_requery[1] = now.QuadPart + f.QuadPart;
        g_requery[2] = now.QuadPart + 3 * f.QuadPart;
    }
    for (auto& r : g_requery)
        if (r && now.QuadPart >= r) {
            r = 0;
            Requery("display state changed");
        }
    // real exclusive-fullscreen state of the swap chain (diagnostics: alt-tab / focus loss drops it)
    if ((g_pollCount & 127) == 0) {
        auto* sc = *reinterpret_cast<IDXGISwapChain**>(game::kSwapChainPtr);
        if (sc) {
            BOOL fs = FALSE;
            IDXGIOutput* out = nullptr;
            if (SUCCEEDED(sc->GetFullscreenState(&fs, &out))) {
                if (out) out->Release();
                if (int(fs != FALSE) != g_exclusive) {
                    g_exclusive = fs != FALSE;
                    diag::Log("display: swap chain %s", fs ? "in exclusive fullscreen" : "windowed");
                    Requery("fullscreen state changed");
                }
            }
        }
    }
    // window moved to another monitor (windowed mode)
    if ((++g_pollCount & 63) == 0) {
        HWND h = GameHwnd();
        if (h && IsWindow(h)) {
            HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY);
            if (mon != g_monitor) Requery("window moved to another monitor");
        }
    }
}

} // namespace display
