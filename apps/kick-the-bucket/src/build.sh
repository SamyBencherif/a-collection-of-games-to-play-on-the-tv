#!/bin/sh
# Rebuilds ../kick-the-bucket for the Orange Pi (ARM64). Only needed if you change the source.
# Shares the launcher's screen, text, gamepad and sound code, so keep both folders on the drive.
set -e
cd "$(dirname "$0")/../../../launcher/src"
A=../../apps/kick-the-bucket
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -static -I. \
    -o "${OUT:-$A/kick-the-bucket}" $A/src/main.c sound.c draw.c display.c -lm -lpthread -s
echo "Built ${OUT:-apps/kick-the-bucket/kick-the-bucket}"
