#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$SCRIPT_DIR/.." && pwd)"
mkdir -p "$PROJ/build"

# 1. Build Linux host SDL2 display & input server (mshdisp)
g++ -O2 -std=c++17 "$SCRIPT_DIR/mshdisp.cc" $(pkg-config --cflags --libs sdl2) -lpthread -o "$PROJ/build/mshdisp"
ls -lh "$PROJ/build/mshdisp"

# 2. Build OHOS x86_64 network bridge daemon (msh_netd) if OHOS_NATIVE_SDK & root exist
SDK="${OHOS_NATIVE_SDK:-}"
ROOT="${OHOS_ROOT:-$PROJ/root}"
if [ -n "$SDK" ] && [ -d "$ROOT/system/lib64" ]; then
    "$SDK/llvm/bin/clang++" \
        --target=x86_64-linux-ohos \
        --sysroot="$SDK/sysroot" \
        -O2 -std=c++17 \
        "$SCRIPT_DIR/msh_netd.cc" \
        -L"$ROOT/system/lib64/platformsdk" \
        -L"$ROOT/system/lib64/chipset-pub-sdk" \
        -L"$ROOT/system/lib64" \
        -Wl,-rpath=/system/lib64:/system/lib64/platformsdk:/system/lib64/chipset-pub-sdk \
        -lipc_core.z -lutils.z -lsamgr_proxy.z \
        -o "$PROJ/build/msh_netd"
    ls -lh "$PROJ/build/msh_netd"
else
    echo "[SKIP] msh_netd: set OHOS_NATIVE_SDK and ensure $ROOT/system/lib64 exists to build it."
fi
