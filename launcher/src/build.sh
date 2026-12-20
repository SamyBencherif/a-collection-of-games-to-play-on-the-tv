#!/bin/sh
# Rebuilds ../bin/pi-launcher for the Orange Pi (ARM64). Only needed if you change the source.
# On a PC this needs an ARM64 cross compiler (package gcc-aarch64-linux-gnu, or aarch64-linux-gnu-gcc on Arch).
set -e
cd "$(dirname "$0")"
CC=${CC:-aarch64-linux-gnu-gcc}
OUT=${OUT:-../bin/pi-launcher}
mkdir -p "$(dirname "$OUT")"
$CC -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -static -o "$OUT" main.c draw.c apps.c input.c display.c run.c -lm -s
echo "Built $OUT"
