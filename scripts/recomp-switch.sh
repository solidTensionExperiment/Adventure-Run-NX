#!/usr/bin/env bash
# recomp-switch.sh — runs N64Recomp against the recomp ELF, producing the
# RecompiledFuncs/ sources used by the Switch (and PC) builds.
#
# This mirrors the upstream `./N64Recomp beetle-adventure-racing-recomp.toml`
# flow documented in BUILDING.md, with the ROM path supplied by the caller.
# The N64Recomp binary is built by scripts/setup.sh if not present.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ROM="${1:?usage: recomp-switch.sh <path-to-rom.z64>}"
ROM="$(cd "$(dirname "$ROM")" && pwd)/$(basename "$ROM")"

# Skip-if-present guard: RecompiledFuncs/ is the generated output of this script (37 MB of C++
# emitted by N64Recomp). When it is already present and non-empty - a prebuilt tree, or a previous
# run - reuse it. The N64Recomp binary below is only built by scripts/setup.sh, which a prebuilt
# tree does not run. Set FORCE_RECOMP=1 to regenerate unconditionally.
if [ -d "$ROOT/RecompiledFuncs" ] && [ -n "$(ls -A "$ROOT/RecompiledFuncs" 2>/dev/null)" ] \
   && [ "${FORCE_RECOMP:-0}" != "1" ]; then
    echo "== RecompiledFuncs/ already present ($(ls "$ROOT/RecompiledFuncs" | wc -l) files);"
    echo "   skipping N64Recomp (set FORCE_RECOMP=1 to regenerate) =="
    exit 0
fi

RECOMP_BIN="$ROOT/N64Recomp"
if [[ "$OSTYPE" == msys || "$OSTYPE" == cygwin || "$OSTYPE" == win32 ]]; then
    RECOMP_BIN="$RECOMP_BIN.exe"
fi

if [ ! -x "$RECOMP_BIN" ]; then
    echo "N64Recomp binary not found at $RECOMP_BIN."
    echo "Build it first: scripts/setup.sh (or setup.ps1) — see BUILDING.md."
    exit 1
fi

echo "== Running N64Recomp =="
cd "$ROOT"
"$RECOMP_BIN" "beetle-adventure-racing-recomp.toml"

echo "== Applying codegen fixups =="
bash scripts/fix-recompiled.sh

echo "== Recompilation complete (RecompiledFuncs/, RecompiledOverlays/) =="
