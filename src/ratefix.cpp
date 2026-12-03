#include "ratefix.h"
#include "diag.h"
#include "game.h"
#include <windows.h>
#include <cmath>
#include <cstring>
#include <vector>

namespace ratefix {

enum class Group { Camera, Vehicle, Traffic, Racer, Unknown };

// One "x += (target - x) * K" instruction whose memory operand K is redirected to our slot.
struct Smoothing {
    const char* name;
    uintptr_t   insn;      // instruction address
    const char* sig;       // unique signature starting at insn
    uint8_t     opOff;     // offset of the 4-byte absolute operand inside the instruction
    uint8_t     lanes;     // 1 = mulss/fmul (float), 4 = mulps (xmmword, needs 16-byte alignment)
    Group       group;
    const char* what;
    uintptr_t   src = 0;   // where to read the original K if the operand points to .data that is filled by a CRT
                           // initializer after our DllMain (0x110F240 <- 0xFB1710, 0x1186F00 <- 0x10262F0)
};

// What each entry is and how it was verified: docs/TECHNICAL.md, section 4.
static const Smoothing kTable[] = {
    {"B1",  0x5D4BF9, "0F 59 05 20 0A FB 00 0F",             3, 4, Group::Camera,  "camera 0x5D4970 +0x4F4 pitch/height"},
    {"B2",  0x5C8F67, "F3 0F 59 15 60 F6 F9 00",             4, 1, Group::Camera,  "camera 0x5C8E40 +0x6D0 (air)"},
    {"B3",  0x5C9077, "F3 0F 59 0D 60 F6 F9 00 F3 0F 58 C8", 4, 1, Group::Camera,  "camera 0x5C8E40 +0x6D0 (ground)"},
    {"B4",  0x5E1D3E, "0F 59 05 40 F2 10 01 0F",             3, 4, Group::Camera,  "camera 0x5E1B20 spring (decay)", 0xFB1710},
    {"B5",  0x5C5DC4, "0F 59 05 A0 07 FB 00 0F",             3, 4, Group::Camera,  "camera 0x5C5BC0 +0x180"},
    {"B13", 0x5E0840, "F3 0F 59 0D 60 F6 F9 00 F3 0F 10",    4, 1, Group::Camera,  "camera 0x5E0xxx [edx+0x54]"},
    {"B8",  0x5761F9, "F3 0F 59 0D B4 C2 FA 00 5F",          4, 1, Group::Vehicle, "vehicle 0x575D20 +0x1BB4"},
    {"B9",  0x5EE287, "F3 0F 59 0D 94 1A FB 00",             4, 1, Group::Traffic, "traffic 0x5EE250 +0x40"},
    // Player racer object (0x6D3C30, once per tick from 0x476A70): fades of two flags (K 0.1) and two values (K 0.05);
    // read by an offset-based float parameter binding on another thread (0xA57199) -- most likely audio mix params.
    {"B10a",0x6D3EE5, "D8 0D 1C 06 FC 00 DE C1",             2, 1, Group::Racer,   "racer 0x6D3C30 +0x274"},
    {"B10b",0x6D3F30, "F3 0F 59 05 1C 06 FC 00",             4, 1, Group::Racer,   "racer 0x6D3C30 +0x278"},
    {"B11a",0x6D3F68, "F3 0F 59 05 60 F6 F9 00 F3 0F 58 C1 8B", 4, 1, Group::Racer, "racer 0x6D3C30 +0x3EC"},
    {"B11b",0x6D3FB2, "F3 0F 59 05 60 F6 F9 00 F3 0F 58 C1 F3", 4, 1, Group::Racer, "racer 0x6D3C30 +0x3F0"},
    // Not recursive (B6/B7: blend into an output matrix) or not identified (B12) -> only with UnknownSmoothing=1.
    {"B6",  0x5DDF9F, "0F 59 05 50 14 FB 00 0F",             3, 4, Group::Unknown, "camera 0x5DDE10 blend -> out+0x30"},
    {"B7",  0x5DDF02, "0F 59 05 40 14 FB 00 0F",             3, 4, Group::Unknown, "camera 0x5DDE10 blend -> stack"},
    {"B12", 0x9CDE67, "0F 59 0D 00 6F 18 01 0F",             3, 4, Group::Unknown, "0x9CDE60 [ecx+0x10]", 0x10262F0},
};
constexpr size_t kCount = sizeof(kTable) / sizeof(kTable[0]);

struct alignas(16) Slot {
    float    k[4];         // K' read by the patched instruction
    uint32_t srcBits[4];   // original K the slot was computed from
    uintptr_t src;         // address of the original constant
    int64_t  units;        // dt the slot was computed for
    int      lanes;
    bool     active;
};
static Slot g_slots[kCount];

static int64_t g_units = game::kUnits60;
static float g_blurScale = 1.0f;     // MotionBlurMatch60: (1/60) / dt

static float Rate(float k, int64_t units) {
    if (units == game::kUnits60) return k;                       // parity: bit-identical at 60 Hz
    if (!(k > 0.f && k < 1.f)) return k;                         // not a smoothing factor: leave it
    double e = double(units) / double(game::kUnits60);           // dt * 60
    return float(1.0 - std::pow(1.0 - double(k), e));
}

static void Recompute(Slot& s, int64_t units) {
    for (int l = 0; l < s.lanes; ++l) {
        uint32_t bits = *reinterpret_cast<const uint32_t*>(s.src + 4 * l);
        if (bits == s.srcBits[l] && units == s.units) continue;
        float k;
        memcpy(&k, &bits, 4);
        s.k[l] = Rate(k, units);
        s.srcBits[l] = bits;
    }
    s.units = units;
}

// ---- TrafficTiming (0x5EFA40) ----
// Original (0x5EFADD..0x5EFB73): counter(+0xA2BDA, byte, 1/300 s units) += 12/10/6/5 if clock.dt is exactly
// 1/25, 1/30, 1/50, 1/60, else nothing; at >= 30 the function sets the 10 Hz "heavy update" flag.
// Replacement: identical for those four dt values, for any other dt the counter advances by dt*300 with the
// fraction carried over (unscaled clock dt, exactly like the original ignores the time scale).
static double g_trafficFrac = 0.0;
static uintptr_t g_trafficThis = 0;

static void __fastcall TrafficCounterStep(uint8_t* traffic) {
    auto clockGet = reinterpret_cast<game::ClockGetFn>(game::kClockGet);
    uint8_t* clock = clockGet(*reinterpret_cast<void**>(game::kSystemPtr));
    uint32_t bits = *reinterpret_cast<uint32_t*>(clock + game::kClockDt);
    uint8_t add;
    if (bits == game::kF_1_25) add = 12;
    else if (bits == game::kF_1_30) add = 10;
    else if (bits == game::kF_1_50) add = 6;
    else if (bits == game::kF_1_60) add = 5;
    else {
        if (reinterpret_cast<uintptr_t>(traffic) != g_trafficThis) {
            g_trafficThis = reinterpret_cast<uintptr_t>(traffic);
            g_trafficFrac = 0.0;
        }
        float dt;
        memcpy(&dt, &bits, 4);
        double u = (dt > 0.f && dt < 1.f) ? g_trafficFrac + double(dt) * 300.0 : g_trafficFrac;
        double whole = std::floor(u);
        g_trafficFrac = u - whole;
        add = uint8_t(int(whole));
    }
    uint8_t c = uint8_t(traffic[game::kTrafficCounter] + add);
    traffic[game::kTrafficCounter] = c;
    auto& t = diag::T();
    t.trafficSteps++;
    if (c >= 30) t.trafficHeavy++;   // the original code that follows sets the heavy-update flag

}

static const char* kTrafficRegion =
    "8B 0D CC DA 0E 01 E8 28 F3 E7 FF F3 0F 10 05 04 93 FA 00 0F 2E 40 10 9F F6 C4 44 7A 09 80 86 DA 2B 0A 00 0C "
    "EB 70 8B 0D CC DA 0E 01 E8 02 F3 E7 FF F3 0F 10 05 B4 1D FA 00 0F 2E 40 10 9F F6 C4 44 7A 09 80 86 DA 2B 0A "
    "00 0A EB 4A 8B 0D CC DA 0E 01 E8 DC F2 E7 FF F3 0F 10 05 48 87 FA 00 0F 2E 40 10 9F F6 C4 44 7A 09 80 86 DA "
    "2B 0A 00 06 EB 24 8B 0D CC DA 0E 01 E8 B6 F2 E7 FF F3 0F 10 05 5C C3 F9 00 0F 2E 40 10 9F F6 C4 44 7A 07 80 "
    "86 DA 2B 0A 00 05 8A 86 DA 2B 0A 00 3C 1E";
constexpr uintptr_t kTrafficFrom = 0x5EFADD, kTrafficTo = 0x5EFB73;

// ---- motion blur (0x8CA3B6: movss xmm0,[esp+0x1C] -> call stub; nop) ----
static __declspec(naked) void MotionBlurStub() {
    __asm {
        movss xmm0, dword ptr [esp + 0x20]   // +4: our return address
        mulss xmm0, dword ptr [g_blurScale]
        ret
    }
}

// ---- camera shake (impact / speed shake), docs/TECHNICAL.md ----
// 0x5DFE90 shake generator: a random-driven spring, one step per call (= per tick), no dt. Six call sites (one per
// camera type). Made rate-independent by stepping it 60 times per second of game time: on the ticks in between the
// state (10 floats) and the camera's RNG (0x2C bytes) are restored after the call, so the camera gets the output of
// the next step without advancing. At 60 Hz every call is a step (bit-identical).
// 0x5CD040 impact shake: intensity(+0x280) -= intensity * p6 per call (p6 = 0.165 from the camera data, or 0.1).
// 0x5E06C0 other shake: *x -= *x * K(data+0x40) per call. Both: K -> 1 - (1 - K)^(dt*60).
using ShakeGenFn = void(__fastcall*)(float* st, void*, float* m, float* p3, float* p4, uint8_t* rng, float* p6,
                                     float* p7, float* p8);
static const ShakeGenFn kShakeGen = reinterpret_cast<ShakeGenFn>(0x5DFE90);
struct ShakeClock { const float* st; int64_t acc; };
static ShakeClock g_shake[16];

static void __fastcall ShakeGen(float* st, void*, float* m, float* p3, float* p4, uint8_t* rng, float* p6,
                                float* p7, float* p8) {
    const int64_t units = g_units;
    if (units == game::kUnits60 || !st || !rng) {
        kShakeGen(st, nullptr, m, p3, p4, rng, p6, p7, p8);
        return;
    }
    ShakeClock* c = nullptr;
    for (auto& e : g_shake) if (e.st == st) { c = &e; break; }
    if (!c) {
        for (auto& e : g_shake) if (!e.st) { c = &e; break; }
        if (!c) c = &g_shake[reinterpret_cast<uintptr_t>(st) / 16 % 16];
        c->st = st;
        c->acc = game::kUnits60;                  // a new shake steps immediately
    }
    c->acc += units;
    if (c->acc >= game::kUnits60) {                 // a 1/60 s step is due
        c->acc -= game::kUnits60;
        if (c->acc >= game::kUnits60) c->acc = 0;   // long tick: one step, no burst
        kShakeGen(st, nullptr, m, p3, p4, rng, p6, p7, p8);
        return;
    }
    float saveSt[10];
    uint8_t saveRng[0x2C];
    memcpy(saveSt, st, sizeof(saveSt));
    memcpy(saveRng, rng, sizeof(saveRng));
    kShakeGen(st, nullptr, m, p3, p4, rng, p6, p7, p8);
    memcpy(st, saveSt, sizeof(saveSt));
    memcpy(rng, saveRng, sizeof(saveRng));
}

using ImpactFn = void(__fastcall*)(void* cam, void*, uint32_t p2, int p3, uint32_t p4, float* p5, float p6,
                                   float* p7, float* p8, float* p9, void* p10, void* p11, float* p12, float p13);
static const ImpactFn kImpact = reinterpret_cast<ImpactFn>(0x5CD040);
static void __fastcall Impact(void* cam, void*, uint32_t p2, int p3, uint32_t p4, float* p5, float p6, float* p7,
                              float* p8, float* p9, void* p10, void* p11, float* p12, float p13) {
    kImpact(cam, nullptr, p2, p3, p4, p5, Rate(p6, g_units), p7, p8, p9, p10, p11, p12, p13);
}

using DecayShakeFn = void(__fastcall*)(float* x, void*, uint32_t p2, uint8_t* data, uint32_t p4, float p5);
static const DecayShakeFn kDecayShake = reinterpret_cast<DecayShakeFn>(0x5E06C0);
static void __fastcall DecayShake(float* x, void*, uint32_t p2, uint8_t* data, uint32_t p4, float p5) {
    float x0 = *x;
    kDecayShake(x, nullptr, p2, data, p4, p5);
    if (g_units != game::kUnits60 && data) {
        float k = Rate(*reinterpret_cast<float*>(data + 0x40), g_units);
        *x = -x0 * k + x0;                         // same operation as the original, with K'
    }
}

static std::vector<uint8_t> CallSig(uintptr_t at, uintptr_t target, const char* tail) {
    std::vector<uint8_t> sig = {0xE8};
    int32_t rel = int32_t(target - (at + 5));
    for (int i = 0; i < 4; ++i) sig.push_back(uint8_t(uint32_t(rel) >> (8 * i)));
    auto t = patch::Bytes(tail);
    sig.insert(sig.end(), t.begin(), t.end());
    return sig;
}

void Register(patch::PatchSet& ps, const config::Settings& cfg) {
    if (cfg.cameraShake) {
        static const struct { uintptr_t at; const char* tail; } gen[] = {
            {0x5C0CE8, "8B E5"}, {0x5C9E05, "80 BE 02 04 00 00 00"}, {0x5CD2B0, "5F"},
            {0x5CFCFD, "8B 86 10 01 00 00"}, {0x5D1254, "0F 28 44 24 50"}, {0x5E070E, "F3 0F 10 0E"}};
        for (const auto& g : gen) {
            char name[32];
            _snprintf_s(name, sizeof(name), _TRUNCATE, "ShakeGen%06X", unsigned(g.at));
            ps.AddRel32(name, g.at, CallSig(g.at, 0x5DFE90, g.tail), reinterpret_cast<const void*>(&ShakeGen));
        }
        static const struct { uintptr_t at; const char* tail; } imp[] = {
            {0x5CF2C6, "0F 28 44 24 20"}, {0x5CF413, "0F 28 44 24 20"}, {0x5D0EE7, "0F 28 05 B0 05 FB 00"}};
        for (const auto& g : imp) {
            char name[32];
            _snprintf_s(name, sizeof(name), _TRUNCATE, "ShakeDecay%06X", unsigned(g.at));
            ps.AddRel32(name, g.at, CallSig(g.at, 0x5CD040, g.tail), reinterpret_cast<const void*>(&Impact));
        }
        ps.AddRel32("ShakeDecay5CD76D", 0x5CD76D, CallSig(0x5CD76D, 0x5E06C0, "5F"),
                    reinterpret_cast<const void*>(&DecayShake));
    }
    for (size_t i = 0; i < kCount; ++i) {
        const Smoothing& e = kTable[i];
        bool on = (e.group == Group::Camera && cfg.cameraSmoothing) ||
                  (e.group == Group::Vehicle && cfg.vehicleSmoothing) ||
                  (e.group == Group::Traffic && cfg.trafficSmoothing) ||
                  (e.group == Group::Racer && cfg.racerSmoothing) ||
                  (e.group == Group::Unknown && cfg.unknownSmoothing);
        Slot& s = g_slots[i];
        auto sig = patch::Bytes(e.sig);
        uint32_t src;
        memcpy(&src, sig.data() + e.opOff, 4);
        s.src = e.src ? e.src : src;
        s.lanes = e.lanes;
        s.units = -1;
        s.active = on;
        if (!on) continue;
        // The first ticks run before the first TimeCore frame: start with the original values.
        for (int l = 0; l < 4; ++l) s.srcBits[l] = 0xFFFFFFFF;
        Recompute(s, game::kUnits60);
        ps.AddOperand(e.name, e.insn, sig, e.opOff, s.k);
    }

    if (cfg.traffic) {
        auto expect = patch::Bytes(kTrafficRegion);
        // expect covers [0x5EFADD, 0x5EFB73) plus the following "mov al,[esi+0xA2BDA]; cmp al,1E" as anchor.
        std::vector<uint8_t> repl(kTrafficTo - kTrafficFrom, 0xCC);
        repl[0] = 0x8B; repl[1] = 0xCE;                                  // mov ecx, esi
        repl[2] = 0xE8;                                                  // call TrafficCounterStep
        int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&TrafficCounterStep) - (kTrafficFrom + 2 + 5));
        memcpy(&repl[3], &rel, 4);
        repl[7] = 0xE9;                                                  // jmp 0x5EFB73
        rel = int32_t(kTrafficTo - (kTrafficFrom + 7 + 5));
        memcpy(&repl[8], &rel, 4);
        ps.Add("TrafficTiming", kTrafficFrom, expect, 0, repl);
    }

    if (cfg.motionBlurMatch60) {
        std::vector<uint8_t> repl = {0xE8, 0, 0, 0, 0, 0x90};
        int32_t rel = int32_t(reinterpret_cast<uintptr_t>(&MotionBlurStub) - (0x8CA3B6 + 5));
        memcpy(&repl[1], &rel, 4);
        ps.Add("MotionBlur", 0x8CA3B6, patch::Bytes("F3 0F 10 44 24 1C 0F C6 C0 00 8D"), 0, repl);
    }
}

static bool g_parityChecked = false;

// Parity self-check: at exactly 1/60 every active slot must hold the original constant bit for bit.
static void ParityCheck() {
    int bad = 0, n = 0;
    for (size_t i = 0; i < kCount; ++i) {
        const Slot& s = g_slots[i];
        if (!s.active) continue;
        for (int l = 0; l < s.lanes; ++l, ++n)
            if (memcmp(&s.k[l], reinterpret_cast<const void*>(s.src + 4 * l), 4) != 0) ++bad;
    }
    diag::Log("parity check at 1/60: %d of %d smoothing constants identical to the game's%s", n - bad, n,
              bad ? "  <-- MISMATCH" : "");
}

void Update(int64_t units) {
    if (units <= 0) units = game::kUnits60;
    for (size_t i = 0; i < kCount; ++i)
        if (g_slots[i].active) Recompute(g_slots[i], units);
    if (units == game::kUnits60 && !g_parityChecked) {
        g_parityChecked = true;
        ParityCheck();
    }
    if (units != g_units) {
        g_units = units;
        g_blurScale = units == game::kUnits60 ? 1.0f : float(double(game::kUnits60) / double(units));
    }
}

void LogTable() {
    for (size_t i = 0; i < kCount; ++i) {
        const Smoothing& e = kTable[i];
        const Slot& s = g_slots[i];
        diag::Log("  %-5s 0x%06X %-8s %s  K=[0x%X]%s", e.name, unsigned(e.insn),
                  e.group == Group::Camera ? "camera" : e.group == Group::Vehicle ? "vehicle"
                  : e.group == Group::Traffic ? "traffic" : e.group == Group::Racer ? "racer" : "unknown",
                  s.active ? "ON " : "off", unsigned(s.src), e.what);
    }
}

} // namespace ratefix
