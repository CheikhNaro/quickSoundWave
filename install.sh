#!/bin/sh
# Compile, installe et relance quickSoundWave
set -e
cd "$(dirname "$0")"
make clean_bin
make install
pkill -x quickSoundWave || true
setsid -f "$HOME/.local/bin/quickSoundWave" >/dev/null 2>&1
sleep 1
pgrep -af quickSoundWave || echo "quickSoundWave ne tourne pas : lance ~/.local/bin/quickSoundWave pour voir l'erreur"
