#!/bin/bash
# burnsweep.sh tag hz... : stationary burnout (gas+brake) recorded at each tick rate -> work/sw_<tag>_<hz>.wav
# (mod with Debug=1; AUDIODEV = output device index from audiocap list, default 1). Analyse: audioana.py --pitch work/sw_<tag>_*.wav
cd "$(dirname "$0")/.."; P="tools/venv/Scripts/python.exe -P"; [ -x tools/venv/Scripts/python.exe ] || P="python -P"; tag=$1; shift; mkdir -p work
for hz in "$@"; do
  $P scripts/modtel.py hz $hz >/dev/null; sleep 1.5
  (sleep 0.3; $P scripts/gamectl.py combo up+down 8) & build/audiocap.exe work/sw_${tag}_$hz.wav 8 ${AUDIODEV:-1} >/dev/null; wait
  sleep 2.5
done
$P scripts/modtel.py hz 0 >/dev/null
