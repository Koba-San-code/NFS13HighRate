# Builds the release archives into release/:
#   NFS13HighRate-v<ver>.zip           full: Ultimate ASI Loader (dinput8.dll) + scripts\ (mod, ini, README, licenses)
#   NFS13HighRate-v<ver>-asi-only.zip  for players who already have an ASI loader
#   SHA256SUMS.txt
# Usage: python scripts/package.py [--url https://github.com/<owner>/<repo>] [--no-build]
# Ultimate ASI Loader is taken from the official release archive in tools/ual/ and checked against the hash in
# THIRD_PARTY_NOTICES.md; the build must use dist/NFS13HighRate.ini (Debug=0).
import hashlib, io, os, re, subprocess, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UAL_ZIP = os.path.join(ROOT, 'tools', 'ual', 'v10.0.3', 'Ultimate-ASI-Loader-NoPDB.zip')
UAL_SHA = 'dd369e099174d095ac62d049beadba14cf33eba310d90111b1966293341e79f5'


def sha(b):
    return hashlib.sha256(b).hexdigest()


def read(p):
    with open(os.path.join(ROOT, p), 'rb') as f:
        return f.read()


def main():
    args = sys.argv[1:]
    url = 'https://github.com/ (see the mod page)'
    if '--url' in args:
        url = args[args.index('--url') + 1]
    if '--no-build' not in args:
        r = subprocess.run(['cmd', '/c', os.path.join(ROOT, 'build.cmd')], cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0 or 'OK: build' not in r.stdout:
            sys.exit('build failed:\n' + r.stdout + r.stderr)
    v = read('src/version.h').decode()
    ver = '.'.join(re.search(r'NFS13HR_VER_%s (\d+)' % k, v).group(1) for k in ('MAJOR', 'MINOR', 'PATCH'))

    ini = read('dist/NFS13HighRate.ini')
    if re.search(rb'^Debug=1', ini, re.M):
        sys.exit('dist ini has Debug=1')
    asi = read('build/NFS13HighRate.asi')
    if ('NFS13HighRate ' + ver).encode() not in asi:
        sys.exit('build/NFS13HighRate.asi is not version ' + ver)
    with zipfile.ZipFile(UAL_ZIP) as z:
        ual = z.read('dinput8.dll')
    if sha(ual) != UAL_SHA:
        sys.exit('Ultimate ASI Loader hash mismatch')
    readme = read('dist/README.txt').decode('utf-8').replace('%VERSION%', ver).replace('%URL%', url)
    readme = readme.replace('\r\n', '\n').replace('\n', '\r\n').encode('utf-8-sig')
    notices = read('THIRD_PARTY_NOTICES.md')

    common = [('scripts/NFS13HighRate.asi', asi), ('scripts/NFS13HighRate.ini', ini),
              ('scripts/NFS13HighRate-README.txt', readme),
              ('scripts/NFS13HighRate-licenses/NFS13HighRate-LICENSE.txt', read('LICENSE'))]
    full = [('dinput8.dll', ual)] + common + [
        ('scripts/NFS13HighRate-licenses/UltimateASILoader-LICENSE.txt', read('dist/licenses/UltimateASILoader-LICENSE.txt')),
        ('scripts/NFS13HighRate-licenses/THIRD_PARTY_NOTICES.md', notices)]
    out = os.path.join(ROOT, 'release')
    os.makedirs(out, exist_ok=True)
    sums = []
    for name, files in (('NFS13HighRate-v%s.zip' % ver, full), ('NFS13HighRate-v%s-asi-only.zip' % ver, common)):
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for arc, data in files:
                zi = zipfile.ZipInfo(arc, date_time=(2026, 12, 3, 0, 0, 0))   # fixed time: reproducible archives
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = 0o644 << 16
                z.writestr(zi, data)
        data = buf.getvalue()
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
        sums.append('%s  %s' % (sha(data), name))
        print('%-40s %8d bytes  %s' % (name, len(data), sha(data)))
    sums.append('%s  NFS13HighRate.asi (v%s)' % (sha(asi), ver))
    with open(os.path.join(out, 'SHA256SUMS.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(sums) + '\n')


main()
