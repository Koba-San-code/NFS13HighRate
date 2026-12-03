// Dev tool: record what the default render device plays (WASAPI loopback) into a WAV file, for measuring the game's
// audio with and without the mod. Usage: audiocap.exe <out.wav> <seconds>
// Build: build.cmd audiocap (x86 is fine).  Writes the mix format as is (usually 32-bit float, 48 kHz, stereo) and a
// sidecar <out.wav>.txt with the QPC time of the first sample, so a recording can be lined up with the mod's log.
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cstdio>
#include <vector>

#pragma comment(lib, "ole32.lib")

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("%s failed 0x%08lX\n", #x, hr_); return 1; } } while (0)

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: audiocap <out.wav> <seconds> [device#] | audiocap list\n"); return 2; }
    CHECK(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    IMMDeviceEnumerator* en = nullptr;
    CHECK(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en));
    IMMDeviceCollection* all = nullptr;
    CHECK(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all));
    UINT count = 0;
    all->GetCount(&count);
    if (!strcmp(argv[1], "list")) {
        // name + current peak level of every active output: shows which device the game is playing on
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* d = nullptr; all->Item(i, &d);
            IPropertyStore* ps = nullptr; d->OpenPropertyStore(STGM_READ, &ps);
            PROPVARIANT v; PropVariantInit(&v); ps->GetValue(PKEY_Device_FriendlyName, &v);
            IAudioMeterInformation* m = nullptr; d->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)&m);
            float peak = 0, mx = 0;
            for (int k = 0; k < 40; ++k) { m->GetPeakValue(&peak); if (peak > mx) mx = peak; Sleep(10); }
            IAudioEndpointVolume* ev = nullptr; float mdb = 0, msc = 0; BOOL emute = 0;
            if (SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&ev))) {
                ev->GetMasterVolumeLevel(&mdb); ev->GetMasterVolumeLevelScalar(&msc); ev->GetMute(&emute);
            }
            printf("%u: peak %.4f  master %.1f dB (%.2f) mute %d  %ls\n", i, mx, mdb, msc, int(emute), v.pwszVal ? v.pwszVal : L"?");
            IAudioSessionManager2* sm = nullptr;
            if (SUCCEEDED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&sm))) {
                IAudioSessionEnumerator* se = nullptr; sm->GetSessionEnumerator(&se);
                int sc = 0; se->GetCount(&sc);
                for (int k = 0; k < sc; ++k) {
                    IAudioSessionControl* c = nullptr; se->GetSession(k, &c);
                    IAudioSessionControl2* c2 = nullptr; c->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&c2);
                    DWORD pid = 0; c2->GetProcessId(&pid);
                    AudioSessionState st; c->GetState(&st);
                    IAudioMeterInformation* sm2 = nullptr; c->QueryInterface(__uuidof(IAudioMeterInformation), (void**)&sm2);
                    ISimpleAudioVolume* vol = nullptr; c->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&vol);
                    float pk = 0, lv = -1; BOOL mute = 0;
                    if (sm2) sm2->GetPeakValue(&pk);
                    if (vol) { vol->GetMasterVolume(&lv); vol->GetMute(&mute); }
                    printf("    session pid %lu state %d peak %.4f volume %.2f mute %d\n", pid, int(st), pk, lv, int(mute));
                }
            }
        }
        return 0;
    }
    if (argc < 3) return 2;
    double seconds = atof(argv[2]);
    IMMDevice* dev = nullptr;
    if (argc > 3) CHECK(all->Item(UINT(atoi(argv[3])), &dev));
    else CHECK(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev));
    IAudioClient* ac = nullptr;
    CHECK(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac));
    WAVEFORMATEX* wf = nullptr;
    CHECK(ac->GetMixFormat(&wf));
    CHECK(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000, 0, wf, nullptr));
    IAudioCaptureClient* cc = nullptr;
    CHECK(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc));

    const UINT32 block = wf->nBlockAlign;
    const UINT64 want = UINT64(seconds * wf->nSamplesPerSec);
    std::vector<BYTE> data;
    data.reserve(size_t(want * block));
    LARGE_INTEGER qpf, t0{};
    QueryPerformanceFrequency(&qpf);
    UINT64 got = 0, firstPos = 0, silentFrames = 0, discont = 0;
    bool first = true;
    CHECK(ac->Start());
    const ULONGLONG deadline = GetTickCount64() + ULONGLONG(seconds * 1000) + 2000;  // an idle device sends no packets
    while (got < want && GetTickCount64() < deadline) {
        Sleep(5);
        UINT32 n = 0;
        CHECK(cc->GetNextPacketSize(&n));
        while (n) {
            BYTE* p; UINT32 frames; DWORD flags; UINT64 pos, qpc;
            CHECK(cc->GetBuffer(&p, &frames, &flags, &pos, &qpc));
            if (first) { first = false; firstPos = pos; t0.QuadPart = LONGLONG(qpc); }  // qpc in 100 ns units
            // fill gaps (device position jumped) with silence so the timeline stays exact
            UINT64 expect = firstPos + got;
            if (pos > expect && pos - expect < wf->nSamplesPerSec * 5ull) {
                data.resize(data.size() + size_t((pos - expect) * block), 0);
                got += pos - expect;
                ++discont;
            }
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) { data.resize(data.size() + size_t(frames) * block, 0); silentFrames += frames; }
            else data.insert(data.end(), p, p + size_t(frames) * block);
            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ++discont;
            got += frames;
            CHECK(cc->ReleaseBuffer(frames));
            CHECK(cc->GetNextPacketSize(&n));
        }
    }
    ac->Stop();

    FILE* f = fopen(argv[1], "wb");
    if (!f) { printf("cannot write %s\n", argv[1]); return 1; }
    DWORD fmtSize = sizeof(WAVEFORMATEX) + wf->cbSize, dataSize = DWORD(data.size());
    DWORD riff = 4 + 8 + fmtSize + 8 + dataSize;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmtSize, 4, 1, f); fwrite(wf, 1, fmtSize, f);
    fwrite("data", 1, 4, f); fwrite(&dataSize, 4, 1, f); fwrite(data.data(), 1, data.size(), f);
    fclose(f);

    char side[MAX_PATH];
    _snprintf_s(side, sizeof(side), _TRUNCATE, "%s.txt", argv[1]);
    if (FILE* s = fopen(side, "w")) {
        // qpc from GetBuffer is in 100 ns units; convert to raw QPC ticks for the mod's log
        fprintf(s, "rate %lu channels %u bits %u tag 0x%X\nfirst_sample_qpc %lld\nqpf %lld\nsilent_frames %llu\ndiscontinuities %llu\n",
                wf->nSamplesPerSec, wf->nChannels, wf->wBitsPerSample, wf->wFormatTag,
                (long long)(double(t0.QuadPart) * double(qpf.QuadPart) / 1e7), (long long)qpf.QuadPart,
                (unsigned long long)silentFrames, (unsigned long long)discont);
        fclose(s);
    }
    printf("wrote %s: %.2f s, %lu Hz, %u ch, %u bit, silent %.2f s, discontinuities %llu\n", argv[1],
           double(got) / wf->nSamplesPerSec, wf->nSamplesPerSec, wf->nChannels, wf->wBitsPerSample,
           double(silentFrames) / wf->nSamplesPerSec, (unsigned long long)discont);
    return 0;
}
