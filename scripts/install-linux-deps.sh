#!/usr/bin/env bash
set -euo pipefail

cat <<'EOF'
Install Ubuntu 24.04 (WSL2 / Linux) build & headless VST3 test prerequisites:

  sudo apt-get update && sudo apt-get install -y \
    build-essential cmake ninja-build pkg-config git curl xvfb \
    libasound2-dev libfreetype-dev libfontconfig1-dev \
    libx11-dev libxcomposite-dev libxcursor-dev libxext-dev \
    libxinerama-dev libxrandr-dev libxrender-dev \
    libgl1-mesa-dev libgtk-3-dev

Optional Tier 3 interactive VST3 host:
  sudo apt-get install -y carla

Verify installed toolchain:
  cmake --version && ninja --version && pkg-config --cflags freetype2 x11 alsa && which xvfb-run
EOF
