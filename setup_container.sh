#!/usr/bin/env bash
set -euo pipefail
PROJ="$(cd "$(dirname "$0")" && pwd)"
ROOT="${OHOS_ROOT:-$PROJ/root}"
ORIG="$PROJ/original"

if [ ! -d "$ROOT/system" ]; then
    echo "[ERROR] Please unpack your HarmonyOS x86_64 PC image into $ROOT first." >&2
    exit 1
fi

mkdir -p "$PROJ/run" "$ORIG" \
  "$ROOT/.fake/proc/sys" "$ROOT/.fake/proc/dsmm" \
  "$ROOT/dev/msh" "$ROOT/dev/input" "$ROOT/dev/memcg" \
  "$ROOT/data/local/tmp" "$ROOT/data/log" \
  "$ROOT/sys/dev/char" "$ROOT/sys/class/input" "$ROOT/sys/devices/virtual/input/input0" \
  "$ROOT/mnt" "$ROOT/storage" "$ROOT/config" "$ROOT/tmp" "$ROOT/log"

# 1. Fake /proc/cmdline (MateBook Pro HAD-W24 identity + msh hardware)
cat > "$ROOT/.fake/proc/cmdline" <<'EOF'
ohos.boot.hardware=msh ohos.boot.sn=MSHX860000000001 ohos.boot.mode=normal ohos.boot.reboot_reason=AP_S_COLDBOOT ohos.boot.root_package=true ohos.boot.msh_zone=Asia/Shanghai devmodel=HAD-W24 certifiedModel=HAD-W24 vendorcountry=all/cn msh_end=1
EOF

# 2. Virtual fstab.msh and init.msh.cfg
mkdir -p "$ROOT/vendor/etc"
cat > "$ROOT/vendor/etc/fstab.msh" <<'EOF'
# msh x86_64 native Linux container: partitions already laid out under root/
/dev/msh/misc /misc none none nofail
EOF
dd if=/dev/zero of="$ROOT/dev/msh/misc" bs=4096 count=16 2>/dev/null || true

cat > "$ROOT/vendor/etc/init.msh.cfg" <<'EOF'
{
    "jobs" : [
        {
            "name" : "pre-init",
            "cmds" : [
                "export PATH /usr/local/bin:/bin:/usr/bin:/system/bin:/vendor/bin"
            ]
        },
        {
            "name" : "post-fs-data",
            "cmds" : [
                "mkdir /data/log/eclog 0770 root log",
                "setparam persist.time.timezone Asia/Shanghai",
                "setparam bootevent.bootanimation.started true",
                "setparam bootevent.bootanimation.finished true",
                "setparam const.security.device_security_level 5"
            ]
        }
    ],
    "services" : []
}
EOF

# Move hardware-specific vendor/etc/init aside on first run (keep backup)
if [ -d "$ROOT/vendor/etc/init" ] && [ ! -d "$ROOT/vendor/etc/init.hw" ]; then
    mv "$ROOT/vendor/etc/init" "$ROOT/vendor/etc/init.hw"
    mkdir -p "$ROOT/vendor/etc/init"
fi

# 3. Mask hardware-only / noisy telemetry services
if [ -f "$PROJ/configs/masked_services.list" ]; then
    for f in $(grep '\.cfg$' "$PROJ/configs/masked_services.list"); do
        target="$ROOT$f"
        if [ -f "$target" ]; then
            mkdir -p "$ORIG$(dirname "$f")"
            [ -f "$ORIG$f" ] || cp -a "$target" "$ORIG$f"
            printf '{"jobs":[],"services":[]}\n' > "$target"
        fi
    done
fi

# Activation lock stub & DRM lazy load stub
mkdir -p "$ROOT/system/etc/drm" "$ROOT/system/profile"
printf '{"plugin_services":{"lazy_load_service":[]}}\n' > "$ROOT/system/etc/drm/drm_plugin_lazyloding.cfg"
if [ -f "$ROOT/system/profile/activation_lock.json" ] && [ ! -f "$ORIG/system/profile/activation_lock.json" ]; then
    mkdir -p "$ORIG/system/profile"
    cp -a "$ROOT/system/profile/activation_lock.json" "$ORIG/system/profile/activation_lock.json"
fi
printf '{"process":"activation_lock","systemability":[]}\n' > "$ROOT/system/profile/activation_lock.json"

# 4. Virtual input FIFOs + sysfs nodes (so OHOS multimodalinput recognizes mouse/touch/keyboard)
for i in 0 1 2 3; do
    p="$ROOT/dev/input/event$i"
    [ -p "$p" ] || { rm -f "$p"; mkfifo "$p"; }
    chmod $((1660 + i)) "$p"
done
printf '%s %s\n' "${MSH_W:-3120}" "${MSH_H:-2080}" > "$ROOT/sys/devices/virtual/input/input0/size"
bash "$PROJ/configs/fix_input_sysfs.sh" "$PROJ"

# 5. Virtual Wi-Fi metadata + run/net config
cat > "$ROOT/dev/msh/wifi" <<'EOF'
ssid=MSH-Linux-WiFi
bssid=02:6d:73:68:00:01
freq=5180
rssi=-45
speed=866
security=0
EOF

python3 - "$PROJ/run/net" <<'PY'
import sys, socket, struct, subprocess
ip = "192.168.1.100"; gw = "192.168.1.1"; dns = "223.5.5.5"; prefix = 24
try:
    out = subprocess.check_output(["ip", "-4", "route", "get", "1.1.1.1"], text=True)
    toks = out.split()
    if "via" in toks: gw = toks[toks.index("via")+1]
    if "src" in toks: ip = toks[toks.index("src")+1]
except Exception:
    pass
to_u32 = lambda s: struct.unpack("<I", socket.inet_aton(s))[0]
with open(sys.argv[1], "w") as f:
    f.write(f"{to_u32(ip)} {prefix} {to_u32(gw)} {to_u32(dns)} 1\n")
print(f"[OK] Configured virtual net: ip={ip}/{prefix} gw={gw} dns={dns}")
PY

# 6. Apply runtime patches (taskpool FFRT fix, appspawn critical bump, default layout, drivers/GLES)
bash "$PROJ/configs/apply_patches.sh" "$ROOT"

echo "[OK] Container setup complete under $PROJ"
