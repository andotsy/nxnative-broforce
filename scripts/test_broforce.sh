#!/bin/bash
# Run on macOS with at least 6 GiB free for the sparse backing tests.
set -euo pipefail
cd "$(dirname "$0")/.."
game=010060A00B53C000
tests=dm/games/$game/tests
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
export TMPDIR="$scratch/"
python3 dm/games/game.py header "$game" "$scratch/game_profile.h"
for name in memory upload display; do
    xcrun clang -O1 -Wall -I dm/host -I "$scratch" "$tests/$name.c" -o "$scratch/$name"
done
"$scratch/upload"
# The picture's shape: DM_ASPECT, operation mode, gates present, build, expected picture
"$scratch/display" - 0 1 e 1280 720
"$scratch/display" - 1 1 e 1920 1080
"$scratch/display" 4:3 0 1 e 960 720
"$scratch/display" 4:3 1 1 e 1440 1080
"$scratch/display" screen 0 1 e 960 720
"$scratch/display" 16:9 0 1 e 1280 720
"$scratch/display" 21:9 0 1 e 1680 720
"$scratch/display" 21:9 1 1 e 1920 1080
"$scratch/display" nan:1 0 1 e 1280 720
"$scratch/display" 4:3:1 0 1 e 1280 720
"$scratch/display" 4:3 0 0 e 1280 720
"$scratch/display" 4:3 0 1 0 1280 720
for size in 4096 3840 $(seq 3584 -128 1024) $(seq 960 -64 512); do
    "$scratch/memory" "$size" 0
    "$scratch/memory" "$size" 1
done
"$scratch/memory" 4096 2
"$scratch/memory" 4096 3
test -z "$(find "$scratch" -name 'broforce-heap-*' -print)"
