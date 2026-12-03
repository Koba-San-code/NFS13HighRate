// NFS13HighRate — native high refresh rate for Need for Speed Most Wanted (2012), NFS13.exe 1.5.0.0.
// Bootstrap + Guard: everything runs synchronously in DllMain (the ASI loader loads us when the game's code is
// ready in memory and before the game's WinMain). All-or-nothing: any signature mismatch -> nothing is patched.
#include "audiofix.h"
#include "config.h"
#include "diag.h"
#include "display.h"
#include "game.h"
#include "patch.h"
#include "ratefix.h"
#include "timecore.h"
#include "version.h"
#include <windows.h>
#include <string>
#include <vector>


namespace {

// Version check only (not patched): proves the code around the patch points is the expected build.
struct Sig { const char* name; uintptr_t addr; const char* bytes; };
const Sig kVersionSigs[] = {
    {"FrameBegin",        0x46FB60, "83 EC 7C 53 55 8B E9 56"},
    {"FrameMain",         0x476F20, "56 8B F1 80 7E 03 00 75 09 C6 86 AE F7 6A 00 01 EB"},
    {"minTicks",          0x4768D7, "8A 8E FC 3A 62 00 88 8E"},
    {"TickLoopDt",        0x47694C, "F3 0F 10 86 10 01 00 00 F3 0F 11 86 C8 00 00 00 F3 0F 11 86 A8 00 00 00"},
    {"SetTickLimits",     0x46F680, "53 56 8B F1 8A 86 00 3B 62 00 8A 8E 01 3B 62 00 33 DB 57 8B BE F8 3A 62"},
    {"Net_IsInOnlineGame",0x4C1EC0, "8B 41 04 33 C9 39 88 20 6A 00 00 0F 95 C0 C3"},
    {"ModeEnum",          0x403520, "83 EC 74 53 55 8B AC 24"},
    {"DeviceInit",        0x89B8D0, "55 8B EC 83 E4 F0 81 EC A4 00 00 00 53 56 57 E8"},
    {"FramePacer_Wait",   0xAC82B0, "83 EC 10 F6 05 D0 26 1A 01 01 53 55 56 57 8B 3D E0 23 F8 00 8B F1 75 0E"},
    {"GetTime100ns",      0xAC6C80, "F6 05 D0 26 1A 01 01 56 8B 35 E0 23 F8 00"},
    {"Clock_Get",         0x46EE10, "8B 41 04 83 C0 38 C3"},
    {"TrafficTiming",     0x5EFA40, "56 8B F1 83 BE 40 2B 0A 00 00 74 09 80 BE E0 2B 0A 00 00 74 0B 0F 57 C0"},
    {"TickLoopLastTicks", 0x4769F0, "89 96 E8 3A 62 00"},
};

patch::PatchSet g_patches;
bool g_installed = false;

std::wstring ModuleDir(HMODULE m) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(m, buf, MAX_PATH);
    std::wstring s(buf, n);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : s.substr(0, p);
}

std::wstring ModuleBaseName(HMODULE m) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(m, buf, MAX_PATH);
    std::wstring s(buf, n);
    size_t p = s.find_last_of(L"\\/");
    if (p != std::wstring::npos) s = s.substr(p + 1);
    size_t d = s.find_last_of(L'.');
    return d == std::wstring::npos ? s : s.substr(0, d);
}

bool CheckImage(std::vector<std::string>& errors) {
    auto base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    if (reinterpret_cast<uintptr_t>(base) != game::kImageBase) {
        errors.push_back("unexpected image base");
        return false;
    }
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    char buf[160];
    bool ok = true;
    if (nt->OptionalHeader.AddressOfEntryPoint != game::kEntryPointRva) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "entry point RVA 0x%X, expected 0x%X (different NFS13.exe build)",
                    unsigned(nt->OptionalHeader.AddressOfEntryPoint), unsigned(game::kEntryPointRva));
        errors.push_back(buf);
        ok = false;
    }
    if (nt->OptionalHeader.SizeOfImage != 0xDDF000) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "SizeOfImage 0x%X, expected 0xDDF000",
                    unsigned(nt->OptionalHeader.SizeOfImage));
        errors.push_back(buf);
        ok = false;
    }
    return ok;
}

void Bootstrap(HMODULE self) {
    std::wstring dir = ModuleDir(self), name = ModuleBaseName(self);
    std::string summary;
    config::Settings cfg = config::Load(dir + L"\\" + name + L".ini", summary);
    diag::Open((dir + L"\\" + name + L".log").c_str(), cfg.log);
    diag::Log("NFS13HighRate " NFS13HR_VERSION " (built " __DATE__ " " __TIME__ ")");
    diag::Log("config: %s", summary.c_str());
    if (!cfg.enabled) {
        diag::Log("Enabled=0: nothing is patched");
        diag::Flush();
        return;
    }

    std::vector<std::string> errors;
    CheckImage(errors);
    for (const auto& s : kVersionSigs) {
        auto bytes = patch::Bytes(s.bytes);
        if (!patch::Matches(s.addr, bytes)) {
            auto hits = patch::FindAll(game::kTextBegin, game::kTextEnd, bytes);
            char buf[160];
            std::string where;
            for (auto h : hits) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, " 0x%X", unsigned(h)); where += buf; }
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s: signature mismatch at 0x%X (found elsewhere:%s)", s.name,
                        unsigned(s.addr), where.empty() ? " none" : where.c_str());
            errors.push_back(buf);
        }
    }

    if (cfg.guardSelfTest) {
        diag::Log("GuardSelfTest=1: adding a deliberately wrong signature");
        g_patches.Add("GuardSelfTest", 0x46FB60, patch::Bytes("83 EC 7C 53 55 8B E9 57"), 0, {0x83});
    }
    display::Register(g_patches, cfg);
    timecore::Register(g_patches, cfg);
    ratefix::Register(g_patches, cfg);
    audiofix::Register(g_patches, cfg);
    g_patches.Verify(errors);

    if (!errors.empty()) {
        diag::Log("GUARD FAILED (%u problems) -- the mod stays inactive, the game runs unmodified:", unsigned(errors.size()));
        for (const auto& e : errors) diag::Log("  %s", e.c_str());
        diag::Log("Supported: NFS13.exe 1.5.0.0 (Steam / EA app / Origin). If every signature fails on that version, "
                  "please report this log.");
        diag::Flush();
        return;
    }

    std::string err;
    if (!g_patches.Apply(err)) {
        diag::Log("patching failed (%s) -- everything reverted, the mod stays inactive", err.c_str());
        diag::Flush();
        return;
    }
    g_installed = true;
    diag::T().active = 1;
    diag::Log("installed %u patches:", unsigned(g_patches.Size()));
    for (const auto& p : g_patches.Items())
        diag::Log("  %-18s 0x%06X (+%u, %u bytes)", p.name.c_str(), unsigned(p.addr), unsigned(p.offset),
                  unsigned(p.repl.size()));
    diag::Log("smoothing constants:");
    ratefix::LogTable();
    display::OnInstalled();
    timecore::OnInstalled();
    diag::Flush();
}

} // namespace

BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        Bootstrap(self);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (reserved == nullptr && g_installed) g_patches.Revert();   // FreeLibrary, not process exit
        diag::Log("unload");
        diag::Flush();
    }
    return TRUE;
}
