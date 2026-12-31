#!/usr/bin/env bash
set -euo pipefail
PROJ="$(cd "$(dirname "$0")" && pwd)"

echo "=== [1/4] Building msh user-space kernel surrogate ==="
bash "$PROJ/runtime/build.sh"

echo "=== [2/4] Building host SDL2 display server (mshdisp) & network bridge (msh_netd) ==="
bash "$PROJ/host/build.sh"

if [ -n "${OHOS_NATIVE_SDK:-}" ]; then
    echo "=== [3/4] Building virtual display VDI drivers (composer + gralloc) ==="
    bash "$PROJ/drivers/build.sh"

    if [ "${BUILD_MESA:-0}" = "1" ]; then
        echo "=== [4/4] Building Mesa virgl OpenGL ES libraries for OHOS x86_64 ==="
        bash "$PROJ/mesa-build/build_mesa.sh"
    else
        echo "=== [4/4] Skipping Mesa virgl build (run with BUILD_MESA=1 to build GPU acceleration) ==="
    fi
else
    echo "[NOTE] OHOS_NATIVE_SDK not set; skipped drivers/ and msh_netd/Mesa builds."
fi

echo "[OK] Build complete."
