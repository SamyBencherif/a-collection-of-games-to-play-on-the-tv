#!/bin/sh
# Rebuilds ../walk-around for the Orange Pi (ARM64). Only needed if you change the source.
# Shares the launcher's screen, text and gamepad code, so keep both folders on the drive.
# The models and texture in this folder are built into the program.
set -e
cd "$(dirname "$0")/../../../launcher/src"
A=../../apps/walk-around
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -static -I. \
    -o "${OUT:-$A/walk-around}" $A/src/main.c draw.c display.c -lm -s
echo "Built ${OUT:-apps/walk-around/walk-around}"
