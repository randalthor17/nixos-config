#!/usr/bin/env bash
# Creates an Ubuntu 24.04 distrobox for MATLAB R2025a. Run from NixOS host.
set -euo pipefail
DBX="nix run nixpkgs#distrobox --"
command -v distrobox >/dev/null && DBX=distrobox

$DBX create --name matlab --image docker.io/library/ubuntu:24.04 --yes \
  --additional-packages "ca-certificates wget unzip xvfb xauth \
    libasound2t64 libgtk-3-0t64 libnss3 libxss1 libgbm1 libx11-xcb1 libxt6t64 \
    libxtst6 libsm6 libxcomposite1 libxdamage1 libxrandr2 libxfixes3 libcups2t64 \
    libgtk2.0-0t64 libatk1.0-0t64 libatk-bridge2.0-0t64 libpango-1.0-0 libcairo2 libgl1 libglu1-mesa \
    libsndfile1 libdrm2 libxkbcommon0 fonts-dejavu gcc g++ make"
echo "Created. Enter with: $DBX enter matlab"
