# Drive the game window for unattended research: screenshots and keyboard input (scan codes via SendInput).
# Usage: gamectl.py shot [out.png]            -> screenshot of the NFS13 window (or full screen)
#        gamectl.py key <name> [hold_s]       -> press a key (enter, esc, up, down, left, right, w, a, s, d, space, f5..f9, ...)
#        gamectl.py hold <name> <seconds>     -> hold a key
#        gamectl.py front                     -> bring the game window to front
import ctypes, ctypes.wintypes as wt, sys, time
u32 = ctypes.WinDLL('user32', use_last_error=True)
SC = {'esc': 0x01, 'enter': 0x1C, 'space': 0x39, 'w': 0x11, 'a': 0x1E, 's': 0x1F, 'd': 0x20, 'q': 0x10, 'e': 0x12,
      'r': 0x13, 'c': 0x2E, 'tab': 0x0F, 'bksp': 0x0E, 'shift': 0x2A, 'ctrl': 0x1D, 'alt': 0x38,
      'f5': 0x3F, 'f6': 0x40, 'f7': 0x41, 'f8': 0x42, 'f9': 0x43, 'f10': 0x44,
      'up': (0x48, 1), 'down': (0x50, 1), 'left': (0x4B, 1), 'right': (0x4D, 1), '1': 0x02, '2': 0x03}


class KI(ctypes.Structure):
    _fields_ = [('wVk', wt.WORD), ('wScan', wt.WORD), ('dwFlags', wt.DWORD), ('time', wt.DWORD), ('extra', ctypes.c_size_t)]


class INP(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [('ki', KI), ('pad', ctypes.c_byte * 32)]
    _anonymous_ = ('u',)
    _fields_ = [('type', wt.DWORD), ('u', _U)]


def send(sc, up, ext):
    i = INP(); i.type = 1
    i.ki = KI(0, sc, 0x0008 | (0x0002 if up else 0) | (0x0001 if ext else 0), 0, 0)
    u32.SendInput(1, ctypes.byref(i), ctypes.sizeof(i))


def code(name):
    v = SC[name]
    return (v[0], True) if isinstance(v, tuple) else (v, False)


def hwnd():
    res = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, l):
        pid = wt.DWORD(); u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if u32.IsWindowVisible(h) and pid.value == target:
            res.append(h)
        return True
    import fpsexp
    target = fpsexp.find_pid() or 0
    u32.EnumWindows(cb, 0)
    return res[0] if res else None


class MI(ctypes.Structure):
    _fields_ = [('dx', wt.LONG), ('dy', wt.LONG), ('data', wt.DWORD), ('flags', wt.DWORD), ('time', wt.DWORD),
                ('extra', ctypes.c_size_t)]


def click_center():
    """Left click in the middle of the primary monitor (activates the game when another app holds the focus)."""
    for flags in (0x8001, 0x0002, 0x0004):        # MOVE|ABSOLUTE, LEFTDOWN, LEFTUP
        i = INP(); i.type = 0
        m = MI(32768, 32768, 0, flags, 0, 0)
        ctypes.memmove(ctypes.addressof(i) + INP.u.offset, ctypes.addressof(m), ctypes.sizeof(m))
        u32.SendInput(1, ctypes.byref(i), ctypes.sizeof(i))
        time.sleep(0.05)


def front():
    # Only restore a minimized window: SW_RESTORE on an exclusive-fullscreen window knocks it out of fullscreen.
    h = hwnd()
    if h:
        if u32.IsIconic(h):
            u32.ShowWindow(h, 9)
        if u32.GetForegroundWindow() != h:
            u32.SetForegroundWindow(h)
            if u32.GetForegroundWindow() != h:
                # foreground lock: a fresh input event lets this process set the foreground window
                send(0x38, False, False); send(0x38, True, False)
                u32.SetForegroundWindow(h)
    return h


if __name__ == '__main__':
    import os
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    cmd = sys.argv[1]
    if cmd == 'shot':
        from PIL import ImageGrab
        out = sys.argv[2] if len(sys.argv) > 2 else 'work/shot.png'
        img = ImageGrab.grab(all_screens=False)
        img.thumbnail((1280, 720)); img.save(out); print(out, img.size)
    elif cmd == 'front':
        print('hwnd', front())
    elif cmd == 'click':
        click_center(); time.sleep(0.3); print('foreground is game:', u32.GetForegroundWindow() == hwnd())
    elif cmd == 'combo':   # combo up+left 2.0
        front(); time.sleep(0.15)
        ks = [code(k) for k in sys.argv[2].split('+')]; dur = float(sys.argv[3])
        for sc, ext in ks: send(sc, False, ext)
        time.sleep(dur)
        for sc, ext in ks: send(sc, True, ext)
    elif cmd in ('key', 'hold'):
        front(); time.sleep(0.15)
        sc, ext = code(sys.argv[2]); dur = float(sys.argv[3]) if len(sys.argv) > 3 else 0.08
        send(sc, False, ext); time.sleep(dur); send(sc, True, ext)
