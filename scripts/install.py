# Development install of the mod into the game folder and clean removal.
# Usage: install.py install [ini-file]   -> dinput8.dll (Ultimate ASI Loader) + scripts\NFS13HighRate.asi/.ini
#        install.py uninstall            -> removes dinput8.dll (if it is ours) and scripts\NFS13HighRate*
#        install.py status
# Only these files are ever written: <game>\dinput8.dll, <game>\scripts\NFS13HighRate*.
import hashlib, os, shutil, sys

GAME = r'C:\Program Files (x86)\Steam\steamapps\common\Need for Speed(TM) Most Wanted'
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UAL = os.path.join(ROOT, 'tools', 'ual', 'v10.0.3', 'x86', 'dinput8.dll')
ASI = os.path.join(ROOT, 'build', 'NFS13HighRate.asi')
INI = os.path.join(ROOT, 'dist', 'NFS13HighRate.ini')
SCR = os.path.join(GAME, 'scripts')
FILES = ['NFS13HighRate.asi', 'NFS13HighRate.ini', 'NFS13HighRate.log']


def sha(p):
    return hashlib.sha256(open(p, 'rb').read()).hexdigest() if os.path.exists(p) else None


def status():
    d = os.path.join(GAME, 'dinput8.dll')
    print('dinput8.dll:', 'absent' if not os.path.exists(d) else ('UAL v10.0.3' if sha(d) == sha(UAL) else 'FOREIGN ' + sha(d)))
    print('scripts\\:', sorted(os.listdir(SCR)) if os.path.isdir(SCR) else 'absent')


def install(ini):
    d = os.path.join(GAME, 'dinput8.dll')
    if os.path.exists(d) and sha(d) != sha(UAL):
        sys.exit('a different dinput8.dll is already in the game folder - not touching it')
    other = {f for f in os.listdir(SCR) if not f.startswith('NFS13HighRate')} if os.path.isdir(SCR) else set()
    if other:
        print('note: scripts\\ contains other files:', other)
    shutil.copyfile(UAL, d)
    os.makedirs(SCR, exist_ok=True)
    shutil.copyfile(ASI, os.path.join(SCR, 'NFS13HighRate.asi'))
    shutil.copyfile(ini, os.path.join(SCR, 'NFS13HighRate.ini'))
    log = os.path.join(SCR, 'NFS13HighRate.log')
    if os.path.exists(log):
        os.remove(log)
    status()


def uninstall():
    d = os.path.join(GAME, 'dinput8.dll')
    if os.path.exists(d):
        if sha(d) == sha(UAL):
            os.remove(d)
        else:
            print('dinput8.dll is not ours - left in place')
    if os.path.isdir(SCR):
        for f in os.listdir(SCR):   # everything of the mod is named NFS13HighRate* (release archive: README, licenses)
            p = os.path.join(SCR, f)
            if f.startswith('NFS13HighRate'):
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    if os.path.isdir(SCR) and not os.listdir(SCR):
        os.rmdir(SCR)
    status()


if __name__ == '__main__':
    c = sys.argv[1] if len(sys.argv) > 1 else 'status'
    if c == 'install':
        install(sys.argv[2] if len(sys.argv) > 2 else INI)
    elif c == 'uninstall':
        uninstall()
    else:
        status()
