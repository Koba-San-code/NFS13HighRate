#!/bin/bash
# Restart the game with a given ini and drive it into free roam. Usage: scripts/devrun.sh <ini> [no-mod]
cd "$(dirname "$0")/.."
P="tools/venv/Scripts/python.exe -P"; [ -x tools/venv/Scripts/python.exe ] || P="python -P"
$P scripts/gameclose.py 2>/dev/null
if [ "$2" == "no-mod" ]; then $P scripts/install.py uninstall; else $P scripts/install.py install "$1"; fi
# the EA launcher sometimes swallows the first request: retry once
for attempt in 1 2; do
  powershell -Command "Start-Process 'steam://rungameid/1262560'"
  for i in $(seq 1 45); do sleep 2; $P -c "import sys; sys.path.insert(0,'scripts'); import fpsexp as F; sys.exit(0 if F.find_pid() else 1)" && break 2; done
  echo "game did not start (attempt $attempt)"
done
sleep 14
# press a key on the title screen until the game clock runs (free roam)
for i in $(seq 1 30); do
  c=$($P -c "
import sys,struct; sys.path.insert(0,'scripts'); import fpsexp as F
p=F.Proc(F.find_pid(),False); g=p.u32(0x10EC5F0); print(p.i64(g+0xC0)/3e6 if g else 0)" 2>/dev/null)
  python -c "import sys; sys.exit(0 if float('${c:-0}')>8 else 1)" && { echo "in world, clock=$c"; exit 0; }
  python -c "import sys; sys.exit(0 if float('${c:-0}')<2.5 else 1)" && $P scripts/gamectl.py key enter >/dev/null
  sleep 3
done
echo "did not reach free roam"; exit 1
