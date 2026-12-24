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
for name in memory upload; do
    xcrun clang -O1 -Wall -I dm/host -I "$scratch" "$tests/$name.c" -o "$scratch/$name"
done
"$scratch/upload"
for size in 4096 3840 $(seq 3584 -128 1024) $(seq 960 -64 512); do
    "$scratch/memory" "$size" 0
    "$scratch/memory" "$size" 1
done
"$scratch/memory" 4096 2
"$scratch/memory" 4096 3
test -z "$(find "$scratch" -name 'broforce-heap-*' -print)"
