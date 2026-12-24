#!/usr/bin/env bash
# build-switch.sh - builds the Nintendo Switch .nro (port/switch/) from devkitPro's MSYS2 shell
# (Windows) or a Linux/macOS shell with devkitPro installed. On Windows, scripts/build-switch.ps1
# runs this same sequence from PowerShell.
#
# Needs: devkitPro with switch-dev, switch-sdl2 and switch-mesa (pacman -S switch-dev switch-sdl2
# switch-mesa switch-libdrm_nouveau), CMake >= 3.24, Ninja, git, and RecompiledFuncs/ generated as for the PC
# build (BUILDING.md: N64Recomp + scripts/fix-recompiled.sh).
#
# Output: dist/switch/adventurerunnx/BeetleAdventureRacing.nro and dist/switch/AdventureRunNX-Installer.nro (needs Python 3)
# Copy the adventurerunnx folder to sdmc:/switch/ and put your own USA ROM in it.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BAR_SWITCH_BUILD_DIR:-$ROOT/build/switch}"
DIST="$ROOT/dist/switch/adventurerunnx"
GLIDEN64_URL="https://github.com/gonetz/GLideN64.git"
GLIDEN64_REV="41c7ba273a6c9afb43c0574cf3cf5d139182d070"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"

if [ ! -f "$ROOT/RecompiledFuncs/funcs.h" ]; then
    echo "RecompiledFuncs/ is missing. Generate it as for the PC build (BUILDING.md):" >&2
    echo "  ./N64Recomp beetle-adventure-racing-recomp.toml && bash scripts/fix-recompiled.sh" >&2
    exit 1
fi

# GLideN64, pinned to the revision DK64Recomp-NX ships on the Switch, plus this port's patch.
GLIDEN64="$ROOT/lib/GLideN64"
if [ ! -d "$GLIDEN64/.git" ]; then
    echo "== fetching GLideN64 $GLIDEN64_REV =="
    git clone --filter=blob:none "$GLIDEN64_URL" "$GLIDEN64"
    git -C "$GLIDEN64" checkout --quiet "$GLIDEN64_REV"
fi
PATCH="$ROOT/port/switch/patches/gliden64-switch.patch"
if git -C "$GLIDEN64" apply --reverse --check --ignore-whitespace "$PATCH" 2>/dev/null; then
    echo "== GLideN64 patch already applied =="
else
    echo "== applying port/switch/patches/gliden64-switch.patch =="
    git -C "$GLIDEN64" apply --ignore-whitespace "$PATCH"
fi

if [ ! -f "$BUILD/build.ninja" ]; then
    cmake -S "$ROOT/port/switch" -B "$BUILD" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake"
fi
JOBS="${BAR_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
cmake --build "$BUILD" -j "$JOBS"

mkdir -p "$DIST"
cp "$BUILD/BeetleAdventureRacing.nro" "$DIST/"

# The installer for the first time, with that .nro inside (port/switch/installer/).
INSTALLER="${BAR_INSTALLER_BUILD_DIR:-$ROOT/build/installer}"
if [ ! -f "$INSTALLER/build.ninja" ]; then
    cmake -S "$ROOT/port/switch/installer" -B "$INSTALLER" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
        -DGAME_NRO="$BUILD/BeetleAdventureRacing.nro"
fi
cmake --build "$INSTALLER" -j "$JOBS"
cp "$INSTALLER/AdventureRunNX-Installer.nro" "$ROOT/dist/switch/"
echo
echo "Built $DIST/BeetleAdventureRacing.nro"
echo "and $ROOT/dist/switch/AdventureRunNX-Installer.nro, which sets everything up on the console."
echo "Copy the adventurerunnx folder to sdmc:/switch/ and add your USA ROM (.z64/.n64/.v64) to it."
