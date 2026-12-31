#!/usr/bin/env bash
set -euo pipefail

PROJ="$(cd "$(dirname "$0")" && pwd)"
MSH="$PROJ/build/msh"
DISP="$PROJ/build/mshdisp"
ROOT="${OHOS_ROOT:-$PROJ/root}"
RUN="$PROJ/run"

if [ ! -x "$MSH" ] || [ ! -x "$DISP" ]; then
    echo "[ERROR] Missing build artifacts ($MSH or $DISP). Run ./build_all.sh first." >&2
    exit 1
fi
if [ ! -x "$ROOT/system/bin/init" ]; then
    echo "[ERROR] HarmonyOS rootfs not found at $ROOT" >&2
    exit 1
fi

# Auto-stop any previous running instance cleanly before starting fresh
if [ -x "$PROJ/stop_native.sh" ]; then
    bash "$PROJ/stop_native.sh" >/dev/null 2>&1 || true
fi

mkdir -p "$RUN" "$ROOT/dev/unix/socket" "$ROOT/dev/__parameters__"
rm -f "$RUN/rt.log" "$RUN/kmsg" "$RUN/init.log" "$RUN/daemon.log" "$RUN/disp.log" \
      "$RUN/virgl.log" "$RUN/msh_netd.log" "$RUN/frame.ppm" \
      /dev/shm/msh-x86-arena /tmp/msh-x86-virgl.sock
rm -rf "$ROOT/dev/unix/socket/"* "$ROOT/dev/__parameters__/"* "$ROOT/dev/socket/"* 2>/dev/null || true

# HarmonyOS VSyncDistributor rejects client PIDs >= 65536 (causes black screen)
PID_MAX=$(cat /proc/sys/kernel/pid_max 2>/dev/null || echo 65535)
if [ "$$" -ge 58000 ] && [ "$PID_MAX" -gt 65535 ]; then
    echo "[ERROR] Host PID ($$) >= 58000 and kernel.pid_max=$PID_MAX (> 65535)." >&2
    echo "        HarmonyOS VSyncDistributor rejects PID >= 65536 (black screen)." >&2
    echo "        Fix once with: sudo sysctl -w kernel.pid_max=65535" >&2
    exit 1
fi

# 0. Start virgl_test_server on host GPU (OpenGL ES 3.x hardware acceleration)
if command -v virgl_test_server >/dev/null 2>&1; then
    EGL_ENV=()
    if [ -n "${EGL_VENDOR_JSON:-}" ]; then
        EGL_ENV=(__EGL_VENDOR_LIBRARY_FILENAMES="$EGL_VENDOR_JSON")
    elif [ -f /usr/share/glvnd/egl_vendor.d/10_nvidia.json ]; then
        EGL_ENV=(__EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/10_nvidia.json)
    fi
    setsid env "${EGL_ENV[@]}" virgl_test_server --use-egl-surfaceless \
        --socket-path /tmp/msh-x86-virgl.sock >"$RUN/virgl.log" 2>&1 </dev/null &
    VPID=$!
    echo "$VPID" > "$RUN/virgl.pid"
    for _ in $(seq 1 50); do
        [ -S /tmp/msh-x86-virgl.sock ] && break
        sleep 0.1
    done
    chmod 666 /tmp/msh-x86-virgl.sock 2>/dev/null || true
    echo "[OK] virgl_test_server (GPU acceleration) running (pid=$VPID)"
else
    echo "[WARN] virgl_test_server not found; falling back to Mesa softpipe (CPU)."
fi

# 1. Start native Linux SDL2 display & input host (mshdisp)
setsid env DISPLAY="${DISPLAY:-:0}" XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}" \
    MSH_W="${MSH_W:-3120}" MSH_H="${MSH_H:-2080}" MSH_DPI="${MSH_DPI:-304}" MSH_HZ="${MSH_HZ:-60}" \
    "$DISP" "$ROOT" "$RUN/frame.ppm" >"$RUN/disp.log" 2>&1 </dev/null &
SPID=$!
echo "$SPID" > "$RUN/disp.pid"

for _ in $(seq 1 50); do
    [ -S /tmp/msh-x86-disp.sock ] && break
    sleep 0.1
done
echo "[OK] mshdisp SDL2 display host running (pid=$SPID, ${MSH_W:-3120}x${MSH_H:-2080}@${MSH_DPI:-304}dpi)"

# 2. Start msh -d (shared arena + binder death watcher)
setsid "$MSH" -d "$ROOT" >"$RUN/daemon.log" 2>&1 </dev/null &
DPID=$!
echo "$DPID" > "$RUN/daemon.pid"

for _ in $(seq 1 50); do
    grep -q "msh: ready" "$RUN/rt.log" 2>/dev/null && break
    sleep 0.1
done
echo "[OK] msh -d running (pid=$DPID)"

# 3. Boot HarmonyOS /system/bin/init directly on Linux kernel (NO VM!)
(cd "$ROOT" && exec setsid "$MSH" "1$ROOT" /system/bin/init /system/bin/init >"$RUN/init.log" 2>&1 </dev/null &)
sleep 0.2
IPID=$(pgrep -f "msh 1$ROOT" | head -n 1 || true)
echo "${IPID:-0}" > "$RUN/init.pid"
echo "[OK] HarmonyOS /system/bin/init started (pid=${IPID:-?})"

# 4. Auto-start msh_netd to register host internet with OHOS NetConnManager
if [ -x "$ROOT/system/bin/msh_netd" ]; then
    (
        sleep 8
        IFACE=$(ip -4 route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="dev"){print $(i+1); exit}}')
        GW=$(ip -4 route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="via"){print $(i+1); exit}}')
        IP=$(ip -4 -o addr show dev "${IFACE:-eth0}" 2>/dev/null | awk '{split($4,a,"/"); print a[1]; exit}')
        DNS_ARGS=$(resolvectl status 2>/dev/null | awk '/Current DNS Server:/{print $NF}' | grep -E '^[0-9]+\.' | head -n 2)
        exec "$MSH" "$ROOT" /system/bin/msh_netd msh_netd \
            "${IFACE:-eth0}" "${IP:-192.168.1.2}" "${GW:-192.168.1.1}" $DNS_ARGS 223.5.5.5 114.114.114.114
    ) >"$RUN/msh_netd.log" 2>&1 </dev/null &
    echo $! > "$RUN/msh_netd.pid"
    echo "[OK] msh_netd network bridge scheduled"
fi
