#!/usr/bin/env bash
set -u
PROJ="$(cd "$(dirname "$0")" && pwd)"

for p in /proc/[0-9]*; do
    pid="${p#/proc/}"
    exe="$(readlink "$p/exe" 2>/dev/null || true)"
    case "$exe" in
        "$PROJ/build/msh"|"$PROJ/build/msh (deleted)"|"$PROJ/build/mshdisp"|"$PROJ/build/mshdisp (deleted)"|*/virgl_test_server)
            kill -9 "$pid" 2>/dev/null || true
            ;;
    esac
done

rm -f /tmp/msh-x86-disp.sock /tmp/msh-x86-virgl.sock /dev/shm/msh-x86-arena
echo "[OK] Stopped all HarmonyOS msh processes, mshdisp, and virgl_test_server"
