#!/usr/bin/env bash
# Cross-compile the BakkesMod plugin DLL on Linux with clang-cl + lld-link + xwin (MSVC CRT / Windows SDK).
#   ./build.sh        -> build/AerialGhostTrainer.dll
#   ./build.sh test   -> native unit tests for the drill logic
# Env: XWIN (default ../tools/xwin, from `xwin --accept-license --arch x86_64 --sdk-version 10.0.22621 splat --output tools/xwin`),
#      AGT_VERSION (overrides the version string in AerialGhostTrainer.h, e.g. 1.2.0)
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(cd .. && pwd)
XWIN=${XWIN:-$ROOT/tools/xwin}
SDK=$ROOT/third_party/BakkesModSDK
IMGUI=$ROOT/third_party/BakkesmodPluginTemplate/IMGUI
OUT=build
mkdir -p "$OUT/obj"

if [[ "${1:-}" == "test" ]]; then
    g++ -std=c++20 -O1 -Wall -Wextra -o "$OUT/test_core" tests/test_core.cpp src/DrillCore.cpp
    exec "$OUT/test_core"
fi

if [[ ! -d "$OUT/sdk-include" || tools/fix_include_case.py -nt "$OUT/sdk-include" ]]; then
    python3 tools/fix_include_case.py "$SDK/include" "$OUT/sdk-include"
fi

CXXFLAGS=(
    --target=x86_64-pc-windows-msvc -fuse-ld=lld
    /std:c++20 /EHsc /O2 /MT /W3 /utf-8 /permissive-
    /DNDEBUG /DWIN32 /D_WINDOWS /D_USRDLL /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS
    -Wno-unused-command-line-argument -Wno-microsoft-include -Wno-nonportable-include-path
    -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas
    -imsvc "$XWIN/crt/include" -imsvc "$XWIN/sdk/include/ucrt"
    -imsvc "$XWIN/sdk/include/um" -imsvc "$XWIN/sdk/include/shared"
    /I "$OUT/sdk-include" /I "$IMGUI" /I src
)
if [[ -n "${AGT_VERSION:-}" ]]; then
    CXXFLAGS+=("/DAGT_VERSION=\"$AGT_VERSION\"")
fi

SRCS=(src/DrillCore.cpp src/AerialGhostTrainer.cpp src/Hud.cpp src/GhostBots.cpp
      "$IMGUI/imgui.cpp" "$IMGUI/imgui_draw.cpp" "$IMGUI/imgui_widgets.cpp")

OBJS=()
pids=()
for s in "${SRCS[@]}"; do
    o="$OUT/obj/$(basename "${s%.cpp}").obj"
    OBJS+=("$o")
    if [[ ! -f "$o" || "$s" -nt "$o" || src/AerialGhostTrainer.h -nt "$o" || src/DrillCore.h -nt "$o" || src/pch.h -nt "$o" ]]; then
        echo "CC $s"
        clang-cl "${CXXFLAGS[@]}" /c "$s" /Fo"$o" &
        pids+=($!)
    fi
done
for p in "${pids[@]}"; do wait "$p"; done

echo "LINK $OUT/AerialGhostTrainer.dll"
lld-link /nologo /DLL /OUT:"$OUT/AerialGhostTrainer.dll" /MACHINE:X64 \
    /LIBPATH:"$XWIN/crt/lib/x86_64" /LIBPATH:"$XWIN/sdk/lib/um/x86_64" /LIBPATH:"$XWIN/sdk/lib/ucrt/x86_64" \
    /LIBPATH:"$SDK/lib" \
    "${OBJS[@]}" pluginsdk.lib winmm.lib user32.lib kernel32.lib
ls -la "$OUT/AerialGhostTrainer.dll"
