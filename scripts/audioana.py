# Analyse recordings from audiocap.exe: spectrogram PNG + envelope/flux statistics.
# Usage: audioana.py <a.wav> [b.wav ...] [--fmax 3000] [--png out.png]
#        audioana.py --pitch <a.wav> [b.wav ...]   -> engine pitch in a steady burnout (120..450 Hz, 3..7.5 s):
#                                                  normal ~295 Hz and following the RPM; frozen ~177 Hz = the >94 fps bug
# Prints per file: RMS, envelope jitter (short-term RMS changes), spectral-flux spikes per second (sudden spectrum changes
# = clicks, restarts, jumps of pitch) and the strongest periodicity of the flux (e.g. a jerk every ~1 s).
import struct, sys
import numpy as np
from PIL import Image


def load(path):
    b = open(path, 'rb').read()
    assert b[:4] == b'RIFF' and b[8:12] == b'WAVE'
    o, fmt, data = 12, None, None
    while o < len(b):
        cid, sz = b[o:o + 4], struct.unpack('<I', b[o + 4:o + 8])[0]
        if cid == b'fmt ':
            fmt = b[o + 8:o + 8 + sz]
        elif cid == b'data':
            data = b[o + 8:o + 8 + sz]
        o += 8 + sz + (sz & 1)
    tag, ch, rate = struct.unpack('<HHI', fmt[:8])
    bits = struct.unpack('<H', fmt[14:16])[0]
    if bits == 32:
        x = np.frombuffer(data, dtype='<f4').astype(np.float64)
    else:
        x = np.frombuffer(data, dtype='<i2').astype(np.float64) / 32768
    x = x[: len(x) // ch * ch].reshape(-1, ch).mean(axis=1)
    return x, rate


def stft(x, n=2048, hop=240):
    w = np.hanning(n)
    frames = np.lib.stride_tricks.sliding_window_view(x, n)[::hop] * w
    return np.abs(np.fft.rfft(frames, axis=1))


def analyse(path, fmax):
    x, rate = load(path)
    hop = rate // 200  # 5 ms
    S = stft(x, 4096, hop)
    fbin = rate / 4096
    kmax = int(fmax / fbin)
    S = S[:, :kmax]
    L = np.log10(S + 1e-6)
    # spectral flux (positive and negative), normalised
    d = np.diff(L, axis=0)
    flux = np.sqrt((d ** 2).mean(axis=1))
    med = np.median(flux)
    spikes = flux > med * 3
    # dominant frequency track (engine tone) in 40..fmax
    k0 = int(40 / fbin)
    peak = (np.argmax(S[:, k0:], axis=1) + k0) * fbin
    rms = np.sqrt(np.convolve(x ** 2, np.ones(hop) / hop, 'valid')[::hop])
    env = 20 * np.log10(rms + 1e-9)
    denv = np.abs(np.diff(env))
    # periodicity of the flux
    f = flux - flux.mean()
    ac = np.correlate(f, f, 'full')[len(f) - 1:]
    ac /= ac[0] + 1e-12
    lo, hi = int(0.15 * 200), min(len(ac) - 1, int(3.0 * 200))
    lag = lo + int(np.argmax(ac[lo:hi]))
    dur = len(x) / rate
    print(f'{path}: {dur:.1f} s  rms {20*np.log10(np.sqrt((x**2).mean())+1e-9):.1f} dBFS  '
          f'flux median {med:.4f} p99 {np.percentile(flux,99):.4f}  spikes>3x {spikes.sum()/dur:.1f}/s  '
          f'env |d| p99 {np.percentile(denv,99):.2f} dB  peakf median {np.median(peak):.0f} Hz sd {np.std(peak):.0f}  '
          f'flux autocorr peak {lag/200:.3f} s ({ac[lag]:.2f})')
    return L, flux


def pitch_track(path, lo=120.0, hi=450.0):
    x, rate = load(path)
    n, hop = 8192, rate // 200
    fr = np.lib.stride_tricks.sliding_window_view(x, n)[::hop] * np.hanning(n)
    S = np.abs(np.fft.rfft(fr, axis=1)); fb = rate / n
    k0, k1 = int(lo / fb), int(hi / fb)
    k = np.argmax(S[:, k0:k1], axis=1) + k0
    i = np.arange(len(k))
    a, b, c = (np.log(S[i, k + d] + 1e-12) for d in (-1, 0, 1))
    return (k + 0.5 * (a - c) / (a - 2 * b + c)) * fb


def pitch_main(paths):
    for p in paths:
        s = pitch_track(p)[600:1500]
        d = np.abs(np.diff(s))
        print('%-28s pitch mean %6.1f Hz sd %5.1f  |df| median %.3f  jumps>5Hz %d' % (p, s.mean(), s.std(), np.median(d), (d > 5).sum()))


def main():
    args = sys.argv[1:]
    if args and args[0] == '--pitch':
        pitch_main(args[1:])
        return
    fmax, png = 3000.0, None
    if '--fmax' in args:
        i = args.index('--fmax'); fmax = float(args[i + 1]); del args[i:i + 2]
    if '--png' in args:
        i = args.index('--png'); png = args[i + 1]; del args[i:i + 2]
    imgs = []
    for p in args:
        L, flux = analyse(p, fmax)
        if png:
            a = L.T[::-1]
            a = (a - np.percentile(a, 5)) / (np.percentile(a, 99.5) - np.percentile(a, 5) + 1e-9)
            a = (np.clip(a, 0, 1) * 255).astype(np.uint8)
            a = np.repeat(a, max(1, 400 // a.shape[0]), axis=0)
            fl = np.clip(flux / (np.percentile(flux, 99.5) + 1e-9), 0, 1)
            strip = np.zeros((60, a.shape[1]), np.uint8)
            for i, v in enumerate(fl[: a.shape[1]]):
                strip[60 - int(v * 59) - 1:, i] = 255
            imgs.append(np.vstack([a, np.full((4, a.shape[1]), 128, np.uint8), strip, np.full((10, a.shape[1]), 0, np.uint8)]))
    if png and imgs:
        w = max(i.shape[1] for i in imgs)
        imgs = [np.pad(i, ((0, 0), (0, w - i.shape[1]))) for i in imgs]
        Image.fromarray(np.vstack(imgs)).save(png)
        print('wrote', png)


main()
