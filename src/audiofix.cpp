// AudioFix — see audiofix.h.
#include "audiofix.h"
#include "diag.h"
#include "game.h"
#include <windows.h>

namespace audiofix {
namespace {

using FlagFn = uint32_t(__fastcall*)(void* renderObj);   // returns the "last tick of the frame" byte in AL
const FlagFn kOrigFlag = reinterpret_cast<FlagFn>(game::kLastTickFlagGetter);
using AudioUpdateFn = void(__fastcall*)(void* audioMgr);
const AudioUpdateFn kOrigAudioUpdate = reinterpret_cast<AudioUpdateFn>(game::kAudioMgrUpdate);

bool    g_enabled = false;
bool    g_debug = false;
bool    g_active = false;     // one of our TimeCore modes this frame
bool    g_due = true;         // this frame's last tick runs the full audio update
int64_t g_acc = 0;            // game time since the last full audio update (3 MHz units)

void SetUpdatedPrevTick(uintptr_t g) {
    if (g) game::at<uint8_t>(g, game::kGameAudioMgr + game::kAudioUpdatedPrevTick) = 1;
}

// Replaces `call 0x897B70` at the gate of the full audio update (0x4B542B in 0x4B5410):
//   update = !updatedPrevTick || lastTickOfFrame || force
// In our modes: lastTickOfFrame && due, and updatedPrevTick reads 1 so the "at least every other tick" term (made
// for frames with several ticks) cannot fire between due frames. `force` (+0x12C70) keeps working.
uint32_t __fastcall Flag(void* renderObj) {
    uint32_t r = kOrigFlag(renderObj);
    if (!g_active) return r;
    SetUpdatedPrevTick(*reinterpret_cast<uintptr_t*>(game::kGamePtr));
    return (r & ~0xFFu) | ((r & 0xFF) && g_due ? 1u : 0u);
}

// The other gates of the audio manager (0x4B1800, IsAudioTick 0x4B1A90 used by ~14 systems, 0x4B5240) decide
// whether a tick is an "audio tick". At 60 fps every tick is one (one tick per frame, each the last of its frame).
// In our modes keep it that way on every tick, also in frames with several ticks: sound systems that fill
// per-tick lists (e.g. the vehicle's audible-RPM modifiers, 0x9B1F70) must run every tick.
uint32_t __fastcall FlagAlways(void* renderObj) {
    uint32_t r = kOrigFlag(renderObj);
    if (!g_active) return r;
    return (r & ~0xFFu) | 1u;
}

// 0x4B5410 ends with updatedPrevTick = <ran this tick>. The rest of the game reads that byte as "this is an audio
// tick" (vehicles compute their audible RPM and its modifier lists only then, 0x9AEA50 / 0x9B1F70): at 60 fps it
// is always 1, so in our modes it must stay 1. Only the command stream to the mixer thread is thinned out.
void __fastcall AudioUpdate(void* am) {
    kOrigAudioUpdate(am);
    if (g_active) game::at<uint8_t>(am, game::kAudioUpdatedPrevTick) = 1;
}

std::vector<uint8_t> CallSig(uintptr_t at, uintptr_t target, const char* tail) {
    std::vector<uint8_t> sig = {0xE8};
    int32_t rel = int32_t(target - (at + 5));
    for (int i = 0; i < 4; ++i) sig.push_back(uint8_t(uint32_t(rel) >> (8 * i)));
    auto t = patch::Bytes(tail);
    sig.insert(sig.end(), t.begin(), t.end());
    return sig;
}

} // namespace

void Register(patch::PatchSet& ps, const config::Settings& cfg) {
    g_enabled = cfg.audioRate;
    g_debug = cfg.debug;
    if (!g_enabled) return;
    // call 0x897B70; cmp byte [esi+0x12C71], 0
    ps.AddRel32("AudioGate", game::kAudioGateCall,
                CallSig(game::kAudioGateCall, game::kLastTickFlagGetter, "80 BE 71 2C 01 00 00"),
                reinterpret_cast<const void*>(&Flag));
    static const struct { uintptr_t addr; const char* tail; } others[] = {
        {0x4B1809, "80 BE 71 2C 01 00 00"}, {0x4B1A9A, "80 BE 71 2C 01 00 00"}, {0x4B5254, "84 C0 74"},
        {0x4B5300, "80 BE 71 2C 01 00 00"}, {0x4B5366, "80 BE 71 2C 01 00 00"}, {0x4B53AE, "80 BE 71 2C 01 00 00"}};
    for (const auto& o : others) {
        char name[32];
        _snprintf_s(name, sizeof(name), _TRUNCATE, "AudioTick%06X", unsigned(o.addr));
        ps.AddRel32(name, o.addr, CallSig(o.addr, game::kLastTickFlagGetter, o.tail),
                    reinterpret_cast<const void*>(&FlagAlways));
    }
    // call 0x4B5410; mov eax, [0x10EDB4C]
    ps.AddRel32("AudioUpdate", game::kAudioMgrUpdateCall,
                CallSig(game::kAudioMgrUpdateCall, game::kAudioMgrUpdate, "A1 4C DB 0E 01"),
                reinterpret_cast<const void*>(&AudioUpdate));
}

void OnFrame(uintptr_t g, bool active, int ticks, int64_t units) {
    if (!g_enabled) return;
    if (!active || (g_debug && diag::T().cmdAudioFix == 1)) {   // Passthrough (or dev A/B "off"): original gate
        g_active = false;
        g_due = true;
        g_acc = game::kUnits60;   // the first frame of our mode is an update frame
        return;
    }
    g_active = true;
    g_acc += int64_t(ticks > 0 ? ticks : 0) * units;
    g_due = g_acc >= game::kUnits60;
    if (g_due) {
        g_acc -= game::kUnits60;
        if (g_acc >= game::kUnits60) g_acc %= game::kUnits60;   // long frame: one update, no burst afterwards
        diag::T().audioUpdates++;
    }
    SetUpdatedPrevTick(g);
}

} // namespace audiofix
