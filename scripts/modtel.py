# Reads the mod's telemetry block (exported symbol NFS13HighRate_Telemetry) from the running game and sends
# debug commands (honoured only with Debug=1, offline).
# Usage: modtel.py status
#        modtel.py frames <seconds> [tag]      -> exact frame intervals (QPC of every TimeCore frame), sim speed
#        modtel.py hz <N|0>                    -> override tick rate (0 = config)
#        modtel.py pass <1|0>                  -> force Passthrough (original pacer)
#        modtel.py tpf <N>                     -> Fixed mode: N ticks per frame (dev experiment; 0/1 = normal)
#        modtel.py audio <0|1>                  -> dev: AudioFix on / behaves as off (A/B)
#        modtel.py stats                       -> ask the mod to write a stats line to its log now
#        modtel.py wait-active [timeout]       -> wait until the mod reports frames
import ctypes, ctypes.wintypes as wt, os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fpsexp as F

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)

# struct Telemetry (src/diag.h), version 1
FMT = '<8sII QqqII fff I QQq iii II iIi'
FIELDS = ['magic', 'version', 'active', 'frames', 'lastQpc', 'qpf', 'mode', 'lastN', 'dt', 'targetHz', 'displayHz',
          'reason', 'ticks', 'transitions', 'gameClock', 'cmdHz', 'cmdPass', 'cmdLogStats', 'trafficSteps', 'trafficHeavy', 'cmdTicksPerFrame', 'audioUpdates', 'cmdAudioFix']
OFF = {}
_o = 0
for _f, _c in zip(FIELDS, ['8s', 'I', 'I', 'Q', 'q', 'q', 'I', 'I', 'f', 'f', 'f', 'I', 'Q', 'Q', 'q', 'i', 'i', 'i', 'I', 'I', 'i', 'I', 'i']):
    OFF[_f] = _o
    _o += struct.calcsize('<' + _c)
MODES = ['Passthrough', 'Fixed', 'DisplayLocked', 'Variable']
REASONS = ['disabled', 'online', 'LockTo30', 'minTicks!=1', 'forceN2', 'debug']


def module_base(h, name):
    arr = (wt.HMODULE * 1024)()
    need = wt.DWORD()
    psapi.EnumProcessModulesEx(h, arr, ctypes.sizeof(arr), ctypes.byref(need), 0x01)  # LIST_MODULES_32BIT
    buf = ctypes.create_unicode_buffer(260)
    for i in range(need.value // ctypes.sizeof(wt.HMODULE)):
        if not arr[i]:
            continue
        psapi.GetModuleBaseNameW(h, arr[i], buf, 260)
        if buf.value.lower() == name.lower():
            return arr[i]
    return None


class Tel:
    def __init__(self, write=False):
        self.pid = F.find_pid()
        if not self.pid:
            raise SystemExit('NFS13.exe is not running')
        self.p = F.Proc(self.pid, write)
        base = module_base(self.p.h, 'NFS13HighRate.asi')
        if not base:
            raise SystemExit('NFS13HighRate.asi is not loaded')
        self.addr = self._export(base, b'NFS13HighRate_Telemetry')
        if self.p.read(self.addr, 8) != b'N13HRTEL':
            raise SystemExit('telemetry magic mismatch')

    def _export(self, base, sym):
        r = self.p.read
        pe = struct.unpack('<I', r(base + 0x3C, 4))[0]
        exp_rva = struct.unpack('<I', r(base + pe + 0x78, 4))[0]
        n_names, f_rva, n_rva, o_rva = struct.unpack('<4I', r(base + exp_rva + 0x18, 16))
        for i in range(n_names):
            nrva = struct.unpack('<I', r(base + n_rva + 4 * i, 4))[0]
            if r(base + nrva, len(sym) + 1) == sym + b'\0':
                ordi = struct.unpack('<H', r(base + o_rva + 2 * i, 2))[0]
                return base + struct.unpack('<I', r(base + f_rva + 4 * ordi, 4))[0]
        raise SystemExit('export not found')

    def read(self):
        raw = self.p.read(self.addr, struct.calcsize(FMT))
        return dict(zip(FIELDS, struct.unpack(FMT, raw)))

    def set(self, field, value):
        self.p.write(self.addr + OFF[field], struct.pack('<i', value))


def fmt(t):
    rs = ','.join(n for i, n in enumerate(REASONS) if t['reason'] >> i & 1) or '-'
    return ('active=%d frames=%d mode=%s reason=%s N=%d dt=%.7f rate=%.3f display=%.3f ticks=%d transitions=%d '
            'clock=%.3fs cmdHz=%d cmdPass=%d' % (t['active'], t['frames'], MODES[t['mode']] if t['mode'] < 4 else t['mode'],
                                                 rs, t['lastN'], t['dt'], t['targetHz'], t['displayHz'], t['ticks'],
                                                 t['transitions'], t['gameClock'] / 3e6, t['cmdHz'], t['cmdPass']))


def frames(tel, secs, tag=''):
    """Exact frame intervals from the mod's own QPC stamps; sim speed from the game clock."""
    t = tel.read()
    qpf = t['qpf']
    last_f = t['frames']; t0 = t
    iv = []; ns = {}; missed = 0; modes = {}
    prev_q = t['lastQpc']
    end = time.perf_counter() + secs
    while time.perf_counter() < end:
        t = tel.read()
        if t['frames'] != last_f:
            if t['frames'] != last_f + 1:
                missed += t['frames'] - last_f - 1
                prev_q = None
            if prev_q is not None:
                iv.append((t['lastQpc'] - prev_q) * 1000.0 / qpf)
            prev_q = t['lastQpc']; last_f = t['frames']
            ns[t['lastN']] = ns.get(t['lastN'], 0) + 1
            modes[t['mode']] = modes.get(t['mode'], 0) + 1
    real = (t['lastQpc'] - t0['lastQpc']) / qpf
    sim = (t['gameClock'] - t0['gameClock']) / 3e6
    ticks = t['ticks'] - t0['ticks']
    tsteps = (t['trafficSteps'] - t0['trafficSteps']) & 0xFFFFFFFF
    theavy = (t['trafficHeavy'] - t0['trafficHeavy']) & 0xFFFFFFFF
    if not iv:
        print(tag, 'no frames'); return None
    m = sum(iv) / len(iv)
    sd = (sum((x - m) ** 2 for x in iv) / len(iv)) ** 0.5
    h = {}
    for x in iv:
        k = round(x * 4) / 4
        h[k] = h.get(k, 0) + 1
    res = dict(frames=len(iv), mean=m, fps=1000 / m, stdev=sd, max=max(iv), min=min(iv), sim_speed=sim / real if real else 0,
               ticks_per_s=ticks / real if real else 0, missed=missed, n=ns, modes={MODES[k]: v for k, v in modes.items()},
               over_1_5x=sum(x > 1.5 * m for x in iv), traffic_steps_per_s=tsteps / real if real else 0,
               traffic_heavy_per_s=theavy / real if real else 0)
    print('%s frames %d mean %.3f ms (%.2f fps) stdev %.3f ms min %.2f max %.2f; >1.5x mean: %d; sim_speed %.4f; '
          'ticks/s %.2f; N %s; modes %s; missed %d' % (tag, len(iv), m, 1000 / m, sd, min(iv), max(iv), res['over_1_5x'],
                                                       res['sim_speed'], res['ticks_per_s'], ns, res['modes'], missed))
    print('  traffic: steps/s %.2f heavy/s %.3f' % (res['traffic_steps_per_s'], res['traffic_heavy_per_s']))
    print('  hist(ms):', ' '.join('%.2f:%d' % (k, v) for k, v in sorted(h.items()) if v > len(iv) * 0.003))
    return res


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'status'
    if cmd == 'status':
        print(fmt(Tel().read()))
    elif cmd == 'frames':
        frames(Tel(), float(sys.argv[2]), sys.argv[3] if len(sys.argv) > 3 else '')
    elif cmd in ('hz', 'pass', 'tpf', 'audio'):
        tel = Tel(True)
        tel.set({'hz': 'cmdHz', 'pass': 'cmdPass', 'tpf': 'cmdTicksPerFrame', 'audio': 'cmdAudioFix'}[cmd], int(sys.argv[2]))
        print(fmt(tel.read()))
    elif cmd == 'stats':
        Tel(True).set('cmdLogStats', 1)
    elif cmd == 'wait-active':
        lim = time.time() + (float(sys.argv[2]) if len(sys.argv) > 2 else 120)
        t = None
        while time.time() < lim:
            try:
                t = Tel().read()
            except SystemExit:
                t = None
            if t and t['frames'] > 0:
                break
            time.sleep(0.5)
        if not t:
            sys.exit('timeout')
        print(fmt(t))
