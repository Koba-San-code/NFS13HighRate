#include "timecore.h"
#include "diag.h"
#include "display.h"
#include "game.h"
#include "ratefix.h"
#include "audiofix.h"
#include <windows.h>
#include <intrin.h>
#include <timeapi.h>
#include <cmath>
#include <cstring>

#pragma comment(lib, "winmm.lib")

namespace timecore {

using game::Pacer;

// ------------------------------------------------------------------------------------------------ helpers

static int64_t g_qpf = 0;
static inline int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Smallest float f with f*3e6 >= units: the game clock adds trunc(dt*ts*3e6) per tick (0xAC8540, __ftol2),
// so this float makes the clock advance by exactly `units` (zero drift). For 50000 it is 0x3C888889 = 1/60 (parity).
static float DtFloat(int64_t units) {
    float f = float(double(units) / 3e6);
    while (double(f) * 3e6 < double(units)) f = nextafterf(f, 1.f);
    for (;;) {
        float g = nextafterf(f, 0.f);
        if (double(g) * 3e6 >= double(units)) f = g;
        else break;
    }
    return f;
}

// Time on a grid of tick periods, exact: whole QPC ticks + remainder in 1/3e6 QPC ticks.
struct GridTime {
    int64_t whole = 0;
    int64_t rem = 0;   // [0, 3e6)
    void Set(int64_t qpc) { whole = qpc; rem = 0; }
    void Add(int64_t ticks, int64_t units) {            // += ticks * units/3e6 seconds
        int64_t total = ticks * units * g_qpf;            // in QPC/3e6 units; <= 8 * 1e5 * 1e10 fits
        whole += total / game::kClockHz;
        rem += total % game::kClockHz;
        if (rem >= game::kClockHz) { rem -= game::kClockHz; ++whole; }
        if (rem < 0) { rem += game::kClockHz; --whole; }
    }
    int64_t Ceil() const { return whole + (rem > 0 ? 1 : 0); }
    double Minus(int64_t qpc) const { return double(whole - qpc) + double(rem) / double(game::kClockHz); }
};

// High-resolution waitable timer + short spin. Learns its own oversleep to pick the spin margin.
struct Waiter {
    HANDLE timer = nullptr;
    bool   highRes = false;
    double marginTicks = 0;      // spin margin, QPC ticks
    double oversleepEma = 0;     // QPC ticks
    void Init() {
        timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/,
                                       TIMER_ALL_ACCESS);
        highRes = timer != nullptr;
        if (!timer) {
            timeBeginPeriod(1);
            timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        }
        oversleepEma = 0.0003 * double(g_qpf);
        marginTicks = 0.001 * double(g_qpf);
    }
    void Until(int64_t deadline) {
        for (;;) {
            int64_t now = Qpc();
            int64_t rem = deadline - now;
            if (rem <= 0) return;
            if (timer && double(rem) > marginTicks + 0.0002 * double(g_qpf)) {
                int64_t sleepTicks = rem - int64_t(marginTicks);
                LARGE_INTEGER due;
                due.QuadPart = -(sleepTicks * 10000000 / g_qpf);
                if (due.QuadPart < 0 && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) {
                    WaitForSingleObject(timer, INFINITE);
                    int64_t over = Qpc() - (now + sleepTicks);
                    oversleepEma += (double(over) - oversleepEma) * 0.05;
                    double m = oversleepEma * 1.5 + 0.0002 * double(g_qpf);
                    double lo = 0.0003 * double(g_qpf), hi = 0.003 * double(g_qpf);
                    marginTicks = m < lo ? lo : (m > hi ? hi : m);
                    continue;
                }
            }
            _mm_pause();
        }
    }
};

// ------------------------------------------------------------------------------------------------ state

static config::Settings g_cfg;
static Waiter g_wait;
static game::FramePacerWaitFn g_orig = reinterpret_cast<game::FramePacerWaitFn>(game::kFramePacerWait);
static game::GetTime100nsFn g_origTime = reinterpret_cast<game::GetTime100nsFn>(game::kGetTime100ns);

static Mode     g_mode = Mode::Passthrough;   // effective mode of the previous frame
static uint32_t g_reason = 0;
static bool     g_started = false;
static int64_t  g_units = game::kUnits60;     // current tick length in 3 MHz units
static float    g_dt = 0, g_dt2 = 0;
static int64_t  g_dtFor = -1;

static GridTime g_front;           // Fixed: release time of the next frame (minT = 1)
static int64_t  g_lastRelease = 0; // QPC at the end of the previous Wait (any mode)
static double   g_nextDue = 0;     // QPC when the next frame is due according to the ticks just issued
static int      g_lastN = 1;

// DisplayLocked
static double g_dlErr = 0;
static double g_dlRealSum = 0, g_dlSimSum = 0;
static int64_t g_dlWindowStart = 0;
static int    g_dlBadWindows = 0;
static bool   g_vsyncIneffective = false;
static int    g_lastSync = -1;
// Watchdog retry: a fallback to Fixed is not permanent (loading screens present without waiting for the vblank).
static int64_t g_dlRetryAt = 0;        // QPC when DisplayLocked is tried again
static double  g_dlBackoff = 5.0;      // seconds until the next try, doubles up to 60 on repeated failures
static int64_t g_dlGoodSince = 0;      // QPC since DisplayLocked has been running without complaints
static int     g_dlFastFrames = 0;     // consecutive frames much shorter than the refresh period

// Variable
static double g_varFrac = 0;

// DisplayLocked / Variable: time the previous frame "paid" for
static double g_prevAnchor = 0;
static int64_t g_loggedUnits = 0;

// A/B
static bool g_abTo60 = false;
static bool g_abKeyDown = false;

// stats window
struct Stats {
    int64_t start = 0;
    int64_t clockStart = 0;
    uint64_t frames = 0, ticks = 0, passFrames = 0;
    uint64_t n0 = 0, n1 = 0, n2 = 0, n3 = 0;
    double sum = 0, sum2 = 0, maxIv = 0;
    void Reset(int64_t now, int64_t clock) { *this = Stats(); start = now; clockStart = clock; }
};
static Stats g_st;

static const char* ModeName(Mode m) {
    switch (m) {
    case Mode::Passthrough: return "Passthrough";
    case Mode::Fixed: return "Fixed";
    case Mode::DisplayLocked: return "DisplayLocked";
    case Mode::Variable: return "Variable";
    }
    return "?";
}

static void ReasonText(uint32_t r, char* buf, size_t n) {
    buf[0] = 0;
    struct { uint32_t bit; const char* s; } names[] = {
        {kReasonDisabled, "disabled"}, {kReasonOnline, "online"}, {kReasonLockTo30, "LockTo30"},
        {kReasonMinTicks, "minTicks!=1"}, {kReasonForceN2, "forceN2"}, {kReasonDebug, "debug"}};
    for (auto& e : names)
        if (r & e.bit) {
            if (buf[0]) strcat_s(buf, n, ",");
            strcat_s(buf, n, e.s);
        }
}

// ------------------------------------------------------------------------------------------------ game reads

static bool IsOnline() {
    __try {
        uint8_t* net = *reinterpret_cast<uint8_t**>(game::kNetPtr);
        if (!net) return false;
        uint8_t* st = *reinterpret_cast<uint8_t**>(net + game::kNetState);
        if (!st) return false;
        return *reinterpret_cast<uint32_t*>(st + game::kNetOnlineField) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;   // cannot tell -> behave like the original game
    }
}

static bool LockTo30() {
    __try {
        uint8_t* sys = *reinterpret_cast<uint8_t**>(game::kSystemPtr);
        if (!sys) return false;
        uint8_t* st = *reinterpret_cast<uint8_t**>(sys + 4);
        if (!st) return false;
        uint8_t* settings = *reinterpret_cast<uint8_t**>(st + game::kSystemStateSettings);
        if (!settings) return false;
        return settings[game::kSettingsLockTo30] != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool GameForeground() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// ------------------------------------------------------------------------------------------------ decisions

static double ConfiguredHz(double displayHz) {
    auto& t = diag::T();
    if (g_cfg.debug && t.cmdHz > 0) return double(t.cmdHz);
    if (g_abTo60) return 60.0;
    if (g_cfg.targetHz > 0) return g_cfg.targetHz;
    return displayHz > 0 ? displayHz : 60.0;
}

static int64_t UnitsForHz(double hz) {
    int64_t u = int64_t(std::floor(double(game::kClockHz) / hz + 0.5));
    if (u < game::kClockHz / 400) u = game::kClockHz / 400;
    if (u > game::kClockHz / 20) u = game::kClockHz / 20;
    return u;
}

// The game's own dt values (captured before our first write; 1/60 and 1/30), used in Passthrough.
static uint32_t g_gameDtBits = 0, g_gameDt2Bits = 0;
static bool g_gameDtCaptured = false;

static void SetDtPassthrough(uintptr_t g) {
    game::at<uint32_t>(g, game::kGameDt) = g_gameDtBits;
    game::at<uint32_t>(g, game::kGameDt2) = g_gameDt2Bits;
    memcpy(&g_dt, &g_gameDtBits, 4);
    g_dtFor = -1;
    g_units = game::kUnits60;
    ratefix::Update(game::kUnits60);
}

static void SetDt(uintptr_t g, int64_t units) {
    if (units != g_dtFor) {
        g_dt = DtFloat(units);
        g_dt2 = DtFloat(units * 2);
        g_dtFor = units;
    }
    game::at<float>(g, game::kGameDt) = g_dt;
    game::at<float>(g, game::kGameDt2) = g_dt2;
    g_units = units;
    ratefix::Update(units);
}

// ------------------------------------------------------------------------------------------------ transitions

// Our mode -> original pacer: make its state look like it had been pacing all along, with the next frame due
// at g_nextDue. Original wait: until acc + (now-last) >= (carry+minT-1)*period. After it: carry += lastTicks,
// debt = acc - carry*period; extra ticks only if debt > tol. Without this the stale fields produce a long
// catch-up (mode 1: up to 8 ticks) or a minutes-long one (mode 2).
static void ResyncOriginal(Pacer* p, int minT, int64_t nowQpc) {
    int64_t now100 = g_origTime();
    double dueIn = g_nextDue - double(nowQpc);
    if (dueIn < 0) dueIn = 0;
    if (dueIn > 0.1 * double(g_qpf)) dueIn = 0.1 * double(g_qpf);
    int64_t d100 = int64_t(dueIn * 1e7 / double(g_qpf));
    if (p->carry < 1) p->carry = 1;
    p->last = now100;
    p->acc = int64_t(p->carry + minT - 1) * p->period - d100;
    p->extraReq = 0;
}

// Original pacer -> our mode: reconstruct when its next frame was due (last + lastTicks*period).
static void TakeOver(const Pacer* p, int64_t nowQpc) {
    if (p->carry < 1 || p->period <= 0) {          // pacer never ran (start-up): start now
        g_lastRelease = nowQpc;
        g_nextDue = double(nowQpc);
    } else {
        int64_t now100 = g_origTime();
        int64_t since = now100 - p->last;
        if (since < 0) since = 0;
        double lastQpc = double(nowQpc) - double(since) * double(g_qpf) / 1e7;
        int lt = p->lastTicks > 0 ? p->lastTicks : 1;
        g_lastRelease = int64_t(lastQpc);
        g_nextDue = lastQpc + double(lt) * double(p->period) * double(g_qpf) / 1e7;
    }
    double lo = double(nowQpc) - 0.25 * double(g_qpf), hi = double(nowQpc) + 0.1 * double(g_qpf);
    if (g_nextDue < lo) g_nextDue = lo;
    if (g_nextDue > hi) g_nextDue = hi;
}

static void EnterFixedGrid() {
    g_front.Set(int64_t(std::ceil(g_nextDue)));
}

// ------------------------------------------------------------------------------------------------ stats

static void StatsFrame(uintptr_t g, int64_t now, int n, bool pass) {
    auto& s = g_st;
    if (s.start == 0) s.Reset(now, game::at<int64_t>(g, game::kGameClockTime));
    double iv = double(now - g_lastRelease) * 1000.0 / double(g_qpf);
    if (s.frames > 0 || g_lastRelease) {
        s.sum += iv;
        s.sum2 += iv * iv;
        if (iv > s.maxIv) s.maxIv = iv;
    }
    s.frames++;
    s.ticks += uint64_t(n < 0 ? 0 : n);
    if (pass) s.passFrames++;
    (n <= 0 ? s.n0 : n == 1 ? s.n1 : n == 2 ? s.n2 : s.n3)++;

    auto& t = diag::T();
    bool force = g_cfg.debug && t.cmdLogStats;
    double el = double(now - s.start) / double(g_qpf);
    if (el >= g_cfg.statsInterval || force) {
        int64_t clock = game::at<int64_t>(g, game::kGameClockTime);
        double simSpeed = el > 0 ? double(clock - s.clockStart) / 3e6 / el : 0;
        double mean = s.frames ? s.sum / double(s.frames) : 0;
        double var = s.frames ? s.sum2 / double(s.frames) - mean * mean : 0;
        diag::Log("stats %.1fs: mode=%s rate=%.3f Hz display=%.3f Hz fps=%.2f ticks/s=%.2f sim_speed=%.4f "
                  "frame=%.3f+-%.3f ms max=%.2f n0/1/2/3+=%llu/%llu/%llu/%llu pass=%llu",
                  el, ModeName(g_mode), g_mode == Mode::Passthrough ? 60.0 : 3e6 / double(g_units),
                  display::RefreshHz(), double(s.frames) / el, double(s.ticks) / el, simSpeed, mean,
                  std::sqrt(var > 0 ? var : 0), s.maxIv, s.n0, s.n1, s.n2, s.n3, s.passFrames);
        if (force) t.cmdLogStats = 0;
        s.Reset(now, clock);
    }
}

// ------------------------------------------------------------------------------------------------ the hook

static int __fastcall Wait(Pacer* p, void*, int minT, int maxT, int* outN) {
    uintptr_t g = game::GameFromPacer(p);
    auto& t = diag::T();
    int64_t now = Qpc();
    if (!g_gameDtCaptured) {
        g_gameDtBits = game::at<uint32_t>(g, game::kGameDt);
        g_gameDt2Bits = game::at<uint32_t>(g, game::kGameDt2);
        g_gameDtCaptured = true;
        diag::Log("game dt: 0x%08X / 0x%08X%s, ticks per double step %d", g_gameDtBits, g_gameDt2Bits,
                  g_gameDtBits == game::kF_1_60 && g_gameDt2Bits == game::kF_1_30 ? " (1/60, 1/30 as expected)"
                                                                                  : " (UNEXPECTED)",
                  game::at<int32_t>(g, game::kGameDt2Mult));
    }
    display::Poll();
    double displayHz = display::RefreshHz();

    // A/B toggle (offline, Debug=1)
    if (g_cfg.debug && g_cfg.abKey) {
        bool down = (GetAsyncKeyState(g_cfg.abKey) & 0x8000) != 0;
        if (down && !g_abKeyDown && GameForeground()) {
            g_abTo60 = !g_abTo60;
            diag::Log("A/B: %s", g_abTo60 ? "60 Hz" : "configured rate");
        }
        g_abKeyDown = down;
    }

    // ---- decide the mode for this frame
    uint32_t reason = 0;
    if (!g_cfg.enabled) reason |= kReasonDisabled;
    if (p->mode == 2 || IsOnline()) reason |= kReasonOnline;
    if (LockTo30()) reason |= kReasonLockTo30;
    if (minT != 1) reason |= kReasonMinTicks;
    if (game::at<uint8_t>(g, game::kGameForceN2)) reason |= kReasonForceN2;
    if (g_cfg.debug && t.cmdPass && !(reason & kReasonOnline)) reason |= kReasonDebug;

    Mode mode = Mode::Passthrough;
    double hz = 60.0;
    if (!reason) {
        hz = ConfiguredHz(displayHz);
        int sync = display::SyncInterval();
        if (sync != g_lastSync) {
            g_lastSync = sync; g_vsyncIneffective = false; g_dlBadWindows = 0; g_dlBackoff = 5.0;
        } else if (g_vsyncIneffective && now >= g_dlRetryAt) {
            g_vsyncIneffective = false;   // try DisplayLocked again
            g_dlBadWindows = 0;
            diag::Log("DisplayLocked: trying again");
        }
        switch (g_cfg.mode) {
        case config::ModeSel::Fixed: mode = Mode::Fixed; break;
        case config::ModeSel::Variable: mode = Mode::Variable; break;
        case config::ModeSel::DisplayLocked:
            mode = (sync >= 1 && displayHz > 0 && !g_vsyncIneffective) ? Mode::DisplayLocked : Mode::Fixed;
            break;
        case config::ModeSel::Auto:
            mode = (sync >= 1 && displayHz > 0 && !g_vsyncIneffective && std::fabs(hz - displayHz) < displayHz * 0.005)
                       ? Mode::DisplayLocked : Mode::Fixed;
            break;
        }
    }

    // ---- transitions
    if (!g_started || mode != g_mode || reason != g_reason) {
        char rs[96];
        ReasonText(reason, rs, sizeof(rs));
        if (g_started || mode != Mode::Passthrough)
            diag::Log("mode %s -> %s%s%s (display %.3f Hz, vsync %d, rate %.3f Hz)", g_started ? ModeName(g_mode) : "start",
                      ModeName(mode), reason ? " reason=" : "", rs, displayHz, display::SyncInterval(),
                      mode == Mode::Passthrough ? 60.0 : hz);
        if (mode == Mode::Passthrough && g_started && g_mode != Mode::Passthrough) {
            ResyncOriginal(p, minT, now);
        } else if (mode != Mode::Passthrough && (!g_started || g_mode == Mode::Passthrough)) {
            TakeOver(p, now);
            g_dlErr = 0;
            if (mode == Mode::Fixed) EnterFixedGrid();
        } else if (mode == Mode::Fixed && g_mode != Mode::Fixed) {
            EnterFixedGrid();
        } else if (mode == Mode::DisplayLocked) {
            g_dlErr = 0;
        }
        if (mode == Mode::DisplayLocked) {
            g_dlRealSum = g_dlSimSum = 0;
            g_dlWindowStart = now;
            // the ticks already issued cover the time up to g_nextDue: the next refresh after it is "one tick"
            g_prevAnchor = g_nextDue - double(g_qpf) / (displayHz > 0 ? displayHz : 60.0);
        } else if (mode == Mode::Variable) {
            g_prevAnchor = g_nextDue < double(now) ? g_nextDue : double(now);
        }
        if (g_started && mode != g_mode) t.transitions++;
        g_mode = mode;
        g_reason = reason;
        g_started = true;
    }
    t.passthroughReason = reason;
    t.mode = uint32_t(mode);
    t.displayHz = float(displayHz);

    // ---- Passthrough: the original pacer, 1/60
    if (mode == Mode::Passthrough) {
        SetDtPassthrough(g);
        audiofix::OnFrame(g, false, 0, game::kUnits60);
        int n = g_orig(p, nullptr, minT, maxT, outN);
        int64_t after = Qpc();
        StatsFrame(g, after, n, true);
        g_lastRelease = after;
        g_nextDue = double(after) + double(n) * double(g_qpf) / 60.0;
        g_lastN = n;
        t.frames++;
        t.lastQpc = after;
        t.lastN = uint32_t(n);
        t.dt = g_dt;
        t.targetHz = 60.f;
        t.ticks += uint64_t(n);
        t.gameClock = game::at<int64_t>(g, game::kGameClockTime);
        return n;
    }

    // ---- our modes
    int n = minT, ret;
    int64_t units;
    bool within = true;

    if (mode == Mode::Fixed) {
        units = UnitsForHz(hz);
        if (g_cfg.debug && t.cmdTicksPerFrame > 1 && t.cmdTicksPerFrame <= maxT) {   // dev: N ticks per frame
            minT = t.cmdTicksPerFrame;
            n = minT;
        }
        int64_t tolTicks = g_qpf / 600;                       // same tolerance as the original (1/600 s)
        double P = double(units) * double(g_qpf) / 3e6;
        if (!p->noWait) {
            GridTime target = g_front;
            target.Add(minT - 1, units);
            g_wait.Until(target.Ceil());
        }
        now = Qpc();
        if (!p->noAccum) {
            double late = -g_front.Minus(now) - double(minT - 1) * P - double(tolTicks);
            if (late > 0) n = minT + int(std::ceil(late / P));
        }
        *outN = n;
        ret = n;
        if (n > maxT) {
            within = false;
            ret = maxT;
            if (p->mode != 2) g_front.Set(now);               // drop the rest, like mode 1 of the original
            else g_front.Add(maxT, units);
        } else if (p->noAccum) {
            g_front.Set(now);
            g_front.Add(1, units);
        } else {
            g_front.Add(n, units);
        }
        if (p->mode == 0) {                                   // mode 0: always exactly minT
            ret = minT;
            if (-g_front.Minus(now) > double(g_qpf)) g_front.Set(now);
        }
        g_nextDue = double(g_front.whole);
    } else if (mode == Mode::DisplayLocked) {
        // Present already waited for the vblank: one tick per refresh, the tick length is the refresh period.
        double P = double(g_qpf) / displayHz;
        units = UnitsForHz(displayHz);
        now = Qpc();
        double el = double(now) - g_prevAnchor;
        g_prevAnchor = double(now);
        double x = el + g_dlErr;
        n = int(std::floor(x / P + 0.5));
        if (n < minT) n = minT;
        g_dlErr = (x - double(n) * P) * 0.98;                 // leaky phase error: absorbs jitter, no drift
        if (g_dlErr > P) g_dlErr = P;
        if (g_dlErr < -P) g_dlErr = -P;
        *outN = n;
        ret = n;
        if (n > maxT) {
            within = false;
            ret = maxT;
            if (p->mode != 2) g_dlErr = 0;
        }
        // Watchdog: if frames do not follow the refresh (vsync not effective), fall back to Fixed for a while.
        // Fast path: Present that does not wait for the vblank shows as a run of frames far shorter than the period
        // (each would still get one tick: the game would speed up), so 8 in a row are enough.
        bool fail = false;
        double ratio = 0;
        g_dlFastFrames = (el < 0.6 * P) ? g_dlFastFrames + 1 : 0;
        if (g_dlFastFrames >= 8) fail = true;
        g_dlRealSum += el;
        g_dlSimSum += double(ret) * P;
        if (!fail && double(now - g_dlWindowStart) > 2.0 * double(g_qpf)) {
            ratio = g_dlSimSum > 0 ? g_dlRealSum / g_dlSimSum : 1;
            if (std::fabs(ratio - 1.0) > 0.03) {
                if (++g_dlBadWindows >= 2) fail = true;
            } else {
                g_dlBadWindows = 0;
            }
            g_dlRealSum = g_dlSimSum = 0;
            g_dlWindowStart = now;
        }
        if (fail) {
            if (ratio == 0 && g_dlSimSum > 0) ratio = g_dlRealSum / g_dlSimSum;
            g_vsyncIneffective = true;
            g_dlRetryAt = now + int64_t(g_dlBackoff * double(g_qpf));
            diag::Log("DisplayLocked: frames do not follow the %.3f Hz refresh (%s, real/sim %.3f), using Fixed, "
                      "next try in %.0f s", displayHz, g_dlFastFrames >= 8 ? "frames too fast" : "2 bad windows",
                      ratio, g_dlBackoff);
            g_dlBackoff = g_dlBackoff * 2 > 60.0 ? 60.0 : g_dlBackoff * 2;
            g_dlFastFrames = 0;
            g_dlBadWindows = 0;
            g_dlGoodSince = 0;
        } else {
            if (g_dlGoodSince == 0) g_dlGoodSince = now;
            else if (g_dlBackoff > 5.0 && double(now - g_dlGoodSince) > 30.0 * double(g_qpf)) g_dlBackoff = 5.0;
        }
        g_nextDue = double(now) + P;
    } else {   // Variable
        // frame-rate cap: VariableMaxHz, else TargetHz, else the display refresh; never above 360 (shortest tick)
        double cap = g_cfg.maxHz > 0 ? g_cfg.maxHz : g_cfg.targetHz > 0 ? g_cfg.targetHz : displayHz;
        if (g_cfg.debug && t.cmdHz > 0) cap = t.cmdHz;
        if (!(cap > 0) || cap > 360) cap = 360;
        if (!p->noWait) g_wait.Until(g_lastRelease + int64_t(double(g_qpf) / cap));
        now = Qpc();
        double el = (double(now) - g_prevAnchor) / double(g_qpf);
        g_prevAnchor = double(now);
        if (el < 0) el = 0;
        n = int(std::ceil(el * 30.0 - 1e-6));
        if (n < minT) n = minT;
        double dts = el / double(n);
        if (dts < 1.0 / 360) dts = 1.0 / 360;
        if (dts > 1.0 / 30) dts = 1.0 / 30;
        double u = dts * 3e6 + g_varFrac;
        units = int64_t(std::floor(u));
        g_varFrac = u - double(units);
        *outN = n;
        ret = n;
        if (n > maxT) { within = false; ret = maxT; }
        g_nextDue = double(now) + dts * double(g_qpf);
    }

    if (p->mode == 0) ret = minT;
    if (p->extraReq > 0 && ret == minT) {                     // requested extra ticks (never seen set)
        int e = p->extraReq <= maxT - minT ? p->extraReq : maxT - minT;
        ret += e;
    }
    p->extraReq = 0;
    p->withinMax = within ? 1 : 0;

    SetDt(g, units);
    audiofix::OnFrame(g, true, ret, units);
    if (mode != Mode::Variable && units != g_loggedUnits) {
        diag::Log("tick rate %.3f Hz (dt %d/3e6 s = %.9f, float 0x%08X)", 3e6 / double(units), int(units),
                  double(units) / 3e6, *reinterpret_cast<uint32_t*>(&g_dt));
        g_loggedUnits = units;
    }
    StatsFrame(g, now, ret, false);
    g_lastRelease = now;
    g_lastN = ret;

    t.frames++;
    t.lastQpc = now;
    t.lastN = uint32_t(ret);
    t.dt = g_dt;
    t.targetHz = float(3e6 / double(units));
    t.ticks += uint64_t(ret);
    t.gameClock = game::at<int64_t>(g, game::kGameClockTime);
    return ret;
}

// ------------------------------------------------------------------------------------------------ install

void Register(patch::PatchSet& ps, const config::Settings& cfg) {
    g_cfg = cfg;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpf = f.QuadPart;
    diag::T().qpf = g_qpf;
    ps.AddRel32("PacerCall", game::kPacerCallSite, patch::Bytes("E8 C9 86 65 00 8A 8D D4"),
                reinterpret_cast<const void*>(&Wait));
}

void OnInstalled() {
    g_wait.Init();
    diag::Log("TimeCore: QPF %lld Hz, %s waitable timer", g_qpf, g_wait.highRes ? "high-resolution" : "standard (1 ms)");
}

} // namespace timecore
