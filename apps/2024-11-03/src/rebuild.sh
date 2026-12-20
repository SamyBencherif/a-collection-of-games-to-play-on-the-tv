#!/bin/sh
# Rebuilds ../2024-11-03.pck from original.pck (the itch.io web export, Godot 4.3) and gamepad.gd.
# Only needed if you change gamepad.gd. 2024-11-03.arm64 is Godot's official 4.3-stable Linux ARM64
# runtime (linux_release.arm64 from Godot_v4.3-stable_export_templates.tpz), unchanged.
set -e
cd "$(dirname "$0")"
python3 repack.py original.pck gamepad.gd ../2024-11-03.pck
