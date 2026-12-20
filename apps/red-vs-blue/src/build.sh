#!/bin/sh
# Rebuilds ../red-vs-blue for the Orange Pi (ARM64). Only needed if you change the source.
# Shares the launcher's screen, text and gamepad code, so keep both folders on the drive.
set -e
cd "$(dirname "$0")/../../../launcher/src"
A=../../apps/red-vs-blue
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -static -I. \
    -o "${OUT:-$A/red-vs-blue}" $A/src/main.c sound.c draw.c display.c -lm -lpthread -s
echo "Built ${OUT:-apps/red-vs-blue/red-vs-blue}"
