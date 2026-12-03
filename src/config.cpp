#include "config.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cwctype>

namespace config {

static std::wstring Raw(const std::wstring& ini, const wchar_t* sec, const wchar_t* key) {
    wchar_t buf[256] = {};
    GetPrivateProfileStringW(sec, key, L"", buf, 256, ini.c_str());
    std::wstring s(buf);
    size_t c = s.find_first_of(L";#");          // inline comments
    if (c != std::wstring::npos) s.resize(c);
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    size_t b = 0;
    while (b < s.size() && iswspace(s[b])) ++b;
    s = s.substr(b);
    for (auto& ch : s) ch = wchar_t(towlower(ch));
    return s;
}

static bool Bool(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, bool def) {
    std::wstring v = Raw(ini, sec, key);
    if (v.empty()) return def;
    if (v == L"1" || v == L"true" || v == L"on" || v == L"yes") return true;
    if (v == L"0" || v == L"false" || v == L"off" || v == L"no") return false;
    return def;
}

static double Num(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, double def, double autoVal) {
    std::wstring v = Raw(ini, sec, key);
    if (v.empty()) return def;
    if (v == L"auto") return autoVal;
    wchar_t* end = nullptr;
    double d = wcstod(v.c_str(), &end);
    if (end == v.c_str()) return def;
    return d;
}

Settings Load(const std::wstring& ini, std::string& summary) {
    Settings s;
    s.enabled = Bool(ini, L"Main", L"Enabled", s.enabled);
    s.targetHz = Num(ini, L"Main", L"TargetHz", 0, 0);
    if (s.targetHz != 0 && (s.targetHz < 30 || s.targetHz > 360)) s.targetHz = s.targetHz < 30 ? 30 : 360;
    std::wstring m = Raw(ini, L"Main", L"Mode");
    if (m == L"fixed") s.mode = ModeSel::Fixed;
    else if (m == L"displaylocked" || m == L"display") s.mode = ModeSel::DisplayLocked;
    else if (m == L"variable") s.mode = ModeSel::Variable;
    else s.mode = ModeSel::Auto;
    s.maxHz = Num(ini, L"Main", L"VariableMaxHz", 0, 0);

    double fr = Num(ini, L"Display", L"FullscreenRefresh", -1, -1);
    s.fullscreenRefresh = fr < 0 ? -1 : int(fr + 0.5);

    s.traffic = Bool(ini, L"Fixes", L"Traffic", s.traffic);
    s.cameraSmoothing = Bool(ini, L"Fixes", L"CameraSmoothing", s.cameraSmoothing);
    s.vehicleSmoothing = Bool(ini, L"Fixes", L"VehicleSmoothing", s.vehicleSmoothing);
    s.trafficSmoothing = Bool(ini, L"Fixes", L"TrafficSmoothing", s.trafficSmoothing);
    s.racerSmoothing = Bool(ini, L"Fixes", L"RacerSmoothing", s.racerSmoothing);
    s.unknownSmoothing = Bool(ini, L"Fixes", L"UnknownSmoothing", s.unknownSmoothing);
    s.motionBlurMatch60 = Bool(ini, L"Fixes", L"MotionBlurMatch60", s.motionBlurMatch60);
    s.audioRate = Bool(ini, L"Fixes", L"AudioRate", s.audioRate);
    s.cameraShake = Bool(ini, L"Fixes", L"CameraShake", s.cameraShake);

    s.log = Bool(ini, L"Debug", L"Log", s.log);
    s.debug = Bool(ini, L"Debug", L"Debug", s.debug);
    s.abKey = int(Num(ini, L"Debug", L"ABKey", s.abKey, s.abKey));
    s.statsInterval = Num(ini, L"Debug", L"StatsInterval", s.statsInterval, s.statsInterval);
    if (s.statsInterval < 1) s.statsInterval = 1;
    s.guardSelfTest = Bool(ini, L"Debug", L"GuardSelfTest", false);

    static const char* modeNames[] = {"auto", "fixed", "displaylocked", "variable"};
    char buf[512];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                "Enabled=%d TargetHz=%s%.3g Mode=%s FullscreenRefresh=%d Traffic=%d CameraSmoothing=%d "
                "VehicleSmoothing=%d TrafficSmoothing=%d RacerSmoothing=%d UnknownSmoothing=%d MotionBlurMatch60=%d CameraShake=%d AudioRate=%d Log=%d Debug=%d",
                s.enabled, s.targetHz == 0 ? "auto/" : "", s.targetHz, modeNames[int(s.mode)], s.fullscreenRefresh,
                s.traffic, s.cameraSmoothing, s.vehicleSmoothing, s.trafficSmoothing, s.racerSmoothing, s.unknownSmoothing,
                s.motionBlurMatch60, s.cameraShake, s.audioRate, s.log, s.debug);
    summary = buf;
    return s;
}

} // namespace config
