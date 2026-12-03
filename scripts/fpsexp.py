"""
NFS Most Wanted (2012) frame-rate experiment tool (research only).

Reads and writes DATA fields of the running game's heap object (g_Game) - never code.
Target: NFS13.exe 1.5.0.0 (sha256 3af4dc5f...e971), image base 0x400000, no ASLR.

Hotkeys (global, poll via GetAsyncKeyState):
  F5  E0  original values (period 1/60, dt 1/60)              - baseline
  F6  E1  period 1/120, dt unchanged 1/60                       - expect 2x game speed
  F7  E2  period 1/120, dt 1/120                                - expect normal speed if all use dt field
  F8  E2b period 1/144, dt 1/144
  F9  quit (restores original values)

Every second a line goes to stdout and the log file:
  mode, frames/s (main-thread pacer frames), sim ticks/s, dt, sim speed = ticks/s * dt (1.00 = real time)

Usage: python fpsexp.py [--readonly] [--seconds N] [--log path]
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import struct
import sys
import time

G_GAME_PTR = 0x10EC5F0          # static pointer to the game object
PACER = 0x623AC0                # FramePacer object inside g_Game
P_LAST = PACER + 0x08           # i64, time of last frame (100 ns)
P_PERIOD = PACER + 0x20         # i64, tick period (100 ns); 166666 = 1/60 s
P_ACCUM = PACER + 0x10          # i64, accumulated time; tracks P_CARRY * P_PERIOD
P_TICKS = PACER + 0x28          # int, ticks executed last frame
P_CARRY = PACER + 0x2C          # int, total ticks; wait target = (carry + minTicks) * period
# Changing P_PERIOD alone breaks the invariant accum ~= carry * period: going 1/120 -> 1/60 makes the
# pacer spin for minutes (observed freeze in E2 -> E0). So carry is rescaled by old/new on every switch.
DT_FIELDS = (0x10C,)            # dt source; game copies it to +0xA8/+0xC8 every tick
DT2_FIELD = 0x110               # dt for the "double step" path (2 ticks), 1/30 originally
ORIG_PERIOD = 166666
ORIG_DT = struct.unpack('<f', struct.pack('<I', 0x3C888889))[0]
ORIG_DT2 = struct.unpack('<f', struct.pack('<I', 0x3D088889))[0]

MODES = {
    'E0': (ORIG_PERIOD, None),           # None = original dt
    'E1': (83333, None),
    'E2': (83333, 1.0 / 120.0),
    'E2b': (69444, 1.0 / 144.0),
}
KEYS = {0x74: 'E0', 0x75: 'E1', 0x76: 'E2', 0x77: 'E2b'}  # F5..F8
KEY_QUIT = 0x78  # F9

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
u32 = ctypes.WinDLL('user32')
PROCESS_VM_READ, PROCESS_VM_WRITE, PROCESS_VM_OPERATION, PROCESS_QUERY_LIMITED = 0x10, 0x20, 0x08, 0x1000
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


def find_pid(name='NFS13.exe'):
    import subprocess
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq ' + name, '/FO', 'CSV', '/NH'],
                         capture_output=True, encoding='oem', errors='replace').stdout
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if parts and parts[0].lower() == name.lower():
            return int(parts[1])
    return None


class Proc:
    def __init__(self, pid, write):
        acc = PROCESS_VM_READ | PROCESS_QUERY_LIMITED | (PROCESS_VM_WRITE | PROCESS_VM_OPERATION if write else 0)
        self.h = k32.OpenProcess(acc, False, pid)
        if not self.h:
            raise OSError('OpenProcess failed: %d' % ctypes.get_last_error())

    def read(self, addr, n):
        buf = ctypes.create_string_buffer(n); got = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.h, addr, buf, n, ctypes.byref(got)) or got.value != n:
            raise OSError('read %#x failed: %d' % (addr, ctypes.get_last_error()))
        return buf.raw

    def write(self, addr, data):
        got = ctypes.c_size_t()
        if not k32.WriteProcessMemory(self.h, addr, data, len(data), ctypes.byref(got)) or got.value != len(data):
            raise OSError('write %#x failed: %d' % (addr, ctypes.get_last_error()))

    def u32(self, a): return struct.unpack('<I', self.read(a, 4))[0]
    def i32(self, a): return struct.unpack('<i', self.read(a, 4))[0]
    def i64(self, a): return struct.unpack('<q', self.read(a, 8))[0]
    def f32(self, a): return struct.unpack('<f', self.read(a, 4))[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--readonly', action='store_true')
    ap.add_argument('--seconds', type=float, default=0, help='stop after N seconds (0 = until F9)')
    ap.add_argument('--log', default='work/fpsexp.log')
    ap.add_argument('--vel', help='hex address of a velocity float3 to log every frame (from physfind.py)')
    ap.add_argument('--csv', default='work/speed.csv')
    ap.add_argument('--velfile', help='re-read the velocity address from this file every second (physfind.py writes it)')
    ap.add_argument('--vel2', help='second velocity address, logged as an extra column (backup copy)')
    ap.add_argument('--mode', choices=list(MODES), help='apply this mode at start (no hotkey needed)')
    ap.add_argument('--ctl', help='control file: its content (E0/E1/E2/E2b/QUIT) is polled every 0.25 s')
    a = ap.parse_args()
    vel = int(a.vel, 16) if a.vel else None
    vel2 = int(a.vel2, 16) if a.vel2 else None

    def velfile_addr():
        try:
            return int(open(a.velfile).read().strip(), 16)
        except (OSError, ValueError, TypeError):
            return None
    if a.velfile and velfile_addr():
        vel = velfile_addr()
    csv = open(a.csv, 'a', encoding='utf-8') if vel else None
    if csv:
        csv.write('# session %s vel=%#x vel2=%s\nt,mode,ticks,dt,speed_kmh,speed2_kmh\n' % (
            time.strftime('%Y-%m-%d %H:%M:%S'), vel, hex(vel2) if vel2 else '-'))

    pid = find_pid()
    if not pid:
        sys.exit('NFS13.exe is not running')
    p = Proc(pid, write=not a.readonly)
    g = p.u32(G_GAME_PTR)
    period = p.i64(g + P_PERIOD); dt = p.f32(g + DT_FIELDS[0]); dt2 = p.f32(g + DT2_FIELD)
    # Safety: refuse to write unless the fields hold exactly the values of one of our modes.
    def expected(m):
        per, d = MODES[m]
        d = ORIG_DT if d is None else d
        d2 = ORIG_DT2 if MODES[m][1] is None else 2 * d
        return per, struct.unpack('<f', struct.pack('<f', d))[0], struct.unpack('<f', struct.pack('<f', d2))[0]
    found = [m for m in MODES if expected(m) == (period, dt, dt2)]
    sane = bool(found)
    print('pid %d g_Game %#x period %d dt %.7f dt2 %.7f -> %s' % (
        pid, g, period, dt, dt2, ('OK, current mode ' + found[0]) if sane else 'UNEXPECTED'))
    if not sane and not a.readonly:
        sys.exit('Field values are not the expected originals; not writing anything.')

    log = open(a.log, 'a', encoding='utf-8')
    log.write('\n# session %s pid %d g_Game %#x\n' % (time.strftime('%Y-%m-%d %H:%M:%S'), pid, g))

    def apply(mode):
        if a.readonly:
            return
        per, d = MODES[mode]
        d = ORIG_DT if d is None else d
        d2 = ORIG_DT2 if MODES[mode][1] is None else 2 * d
        old = p.i64(g + P_PERIOD)
        if old != per:
            carry = p.i32(g + P_CARRY)
            p.write(g + P_CARRY, struct.pack('<i', round(carry * old / per)))
            p.write(g + P_PERIOD, struct.pack('<q', per))
        for off in DT_FIELDS:
            p.write(g + off, struct.pack('<f', d))
        p.write(g + DT2_FIELD, struct.pack('<f', d2))

    mode = found[0] if found else 'E0'
    if a.mode and a.mode != mode and not a.readonly:
        mode = a.mode; apply(mode); log.write('# switch %s (--mode)\n' % mode); print('>>> mode', mode)
    ctl_last, ctl_t = None, 0.0
    last_t = p.i64(g + P_LAST); frames = ticks = 0
    t0 = tsec = time.perf_counter(); keydown = set()
    stale_raw, stale_since, stale_warned = None, t0, False
    try:
        while True:
            # hotkeys
            if not a.readonly:
                for vk, m in KEYS.items():
                    down = u32.GetAsyncKeyState(vk) & 0x8000
                    if down and vk not in keydown:
                        mode = m; apply(mode); log.write('# switch %s\n' % mode); print('>>> mode', mode)
                    (keydown.add if down else keydown.discard)(vk)
                if u32.GetAsyncKeyState(KEY_QUIT) & 0x8000:
                    break
                if a.ctl and time.perf_counter() - ctl_t > 0.25:
                    ctl_t = time.perf_counter()
                    try:
                        c = open(a.ctl).read().strip()
                    except OSError:
                        c = None
                    if c == 'QUIT':
                        break
                    if c in MODES and c != ctl_last and c != mode:
                        mode = c; apply(mode); log.write('# switch %s (ctl)\n' % mode); print('>>> mode', mode)
                    ctl_last = c
                # keep target values in place if the game resets them (loading screens etc.)
                if mode != 'E0' and p.i64(g + P_PERIOD) != MODES[mode][0]:
                    apply(mode); log.write('# re-applied %s (game reset period)\n' % mode)
            # frame counting: pacer writes P_LAST once per main-loop frame
            t = p.i64(g + P_LAST)
            if t != last_t:
                last_t = t; frames += 1; tk = p.i32(g + P_TICKS); ticks += tk
                if csv:
                    raw = p.read(vel, 12)
                    vx, vy, vz = struct.unpack('<3f', raw)
                    # a live physics velocity never stays bit-identical for long; a stale copy does
                    # (exact zero = car at rest, physics body asleep -> not stale)
                    if raw != stale_raw or raw == bytes(12):
                        stale_raw, stale_since, stale_warned = raw, time.perf_counter(), False
                    elif not stale_warned and time.perf_counter() - stale_since > 3.0:
                        stale_warned = True
                        csv.write('# STALE velocity address %#x\n' % vel); print('>>> velocity address looks stale')
                        try:
                            import winsound; winsound.Beep(500, 200); winsound.Beep(500, 200)
                        except Exception:
                            pass
                    s2 = -1.0
                    if vel2:
                        wx, wy, wz = struct.unpack('<3f', p.read(vel2, 12))
                        s2 = (wx * wx + wy * wy + wz * wz) ** 0.5 * 3.6
                    csv.write('%.4f,%s,%d,%.6f,%.2f,%.2f\n' % (time.perf_counter() - t0, mode, tk,
                                                                p.f32(g + DT_FIELDS[0]), (vx * vx + vy * vy + vz * vz) ** 0.5 * 3.6, s2))
            now = time.perf_counter()
            if now - tsec >= 1.0:
                el = now - tsec
                d = p.f32(g + DT_FIELDS[0])
                line = '%s %8.1fs  mode=%-3s  fps=%6.1f  ticks/s=%6.1f  dt=%.5f  sim_speed=%.2f' % (
                    time.strftime('%H:%M:%S'), now - t0, mode, frames / el, ticks / el, d, ticks / el * d)
                print(line); log.write(line + '\n'); log.flush()
                if csv:
                    csv.flush()
                    nv = velfile_addr() if a.velfile else None
                    if nv and nv != vel:
                        vel = nv; csv.write('# vel address -> %#x\n' % vel); print('>>> velocity address', hex(vel))
                frames = ticks = 0; tsec = now
                if a.seconds and now - t0 >= a.seconds:
                    break
            time.sleep(0.0002)
    except OSError as e:
        print('process gone or read failed:', e)
    finally:
        if not a.readonly:
            try:
                apply('E0'); print('restored original values')
            except OSError:
                pass
        log.close()
        if csv:
            csv.close()


if __name__ == '__main__':
    main()
