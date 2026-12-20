#!/bin/sh
# Rebuilds ../draw for the Orange Pi (ARM64). Only needed if you change the source.
# Shares the launcher's screen, text and gamepad code, so keep both folders on the drive.
set -e
cd "$(dirname "$0")/../../../launcher/src"
A=../../apps/draw
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -static -I. \
    -o "${OUT:-$A/draw}" $A/src/main.c draw.c display.c -lm -s
echo "Built ${OUT:-apps/draw/draw}"
