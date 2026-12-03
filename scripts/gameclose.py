# Close the game politely (WM_CLOSE to its window) and wait for the process to exit.
import ctypes, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl, fpsexp
h = gamectl.hwnd()
if not h:
    sys.exit('no game window')
ctypes.WinDLL('user32').PostMessageW(h, 0x0010, 0, 0)
for _ in range(120):
    time.sleep(0.5)
    if not fpsexp.find_pid():
        print('closed'); sys.exit(0)
sys.exit('still running')
