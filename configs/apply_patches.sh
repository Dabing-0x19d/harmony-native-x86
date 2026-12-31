#!/usr/bin/env bash
# Apply HarmonyOS x86_64 runtime patches into root/:
#   1. Disable FFRT for @ohos.taskpool (prevents SceneBoard/app taskpool worker hangs on Linux)
#   2. Raise appspawn critical restart threshold so occasional ArkEtsVm preload faults do not reboot init
#   3. Install HAD-W24 default desktop & Dock layout (hw_launcher_default_workspace.json)
#   4. Install built composer/gralloc drivers, msh_netd, and Mesa virgl GLES libs (if built)
#   5. Optional: unhide AppGallery (set UNHIDE_APPGALLERY=1)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT="${1:-$PROJ/root}"
ORIG="$PROJ/original"

if [ ! -d "$ROOT/system" ]; then
    echo "[ERROR] HarmonyOS rootfs not found at: $ROOT" >&2
    exit 1
fi

backup_once() {
    local rel="$1"
    if [ -f "$ROOT/$rel" ] && [ ! -f "$ORIG/$rel" ]; then
        mkdir -p "$ORIG/$(dirname "$rel")"
        cp -a "$ROOT/$rel" "$ORIG/$rel"
    fi
}

# 1. Disable taskpool FFRT mode (fixes SceneBoard AppModel & RdbTaskPool deadlock)
if [ -f "$ROOT/system/etc/param/Runtime.para" ]; then
    backup_once "system/etc/param/Runtime.para"
    if ! grep -q "persist.commonlibrary.taskpooldisableffrt" "$ROOT/system/etc/param/Runtime.para"; then
        printf '\npersist.commonlibrary.taskpooldisableffrt=1\n' >> "$ROOT/system/etc/param/Runtime.para"
        echo "[OK] Added persist.commonlibrary.taskpooldisableffrt=1 to Runtime.para"
    fi
fi

# 2. Bump appspawn critical limit from [1, 4, 240] to [1, 20, 240]
if [ -f "$ROOT/system/etc/init/appspawn.cfg" ]; then
    backup_once "system/etc/init/appspawn.cfg"
    sed -i 's/"critical"[[:space:]]*:[[:space:]]*\[1,[[:space:]]*4,[[:space:]]*240\]/"critical" : [1, 20, 240]/' "$ROOT/system/etc/init/appspawn.cfg"
    echo "[OK] Updated appspawn.cfg critical threshold"
fi

# 3. Install default desktop & Dock layout for HAD-W24
mkdir -p "$ROOT/sys_prod/variant/hw_oem/HAD-W24/etc" "$ROOT/sys_prod/etc"
for fname in hw_launcher_default_workspace.json hw_launcher_2in1_pc_workspace.json; do
    cp -f "$SCRIPT_DIR/hw_launcher_default_workspace.json" "$ROOT/sys_prod/variant/hw_oem/HAD-W24/etc/$fname"
    cp -f "$SCRIPT_DIR/hw_launcher_default_workspace.json" "$ROOT/sys_prod/etc/$fname"
done
echo "[OK] Installed default desktop & Dock layout"

# 4. Install built drivers, msh_netd, and Mesa virgl GLES libraries if present
if [ -f "$PROJ/build/drivers/libdisplay_buffer_vdi_impl.z.so" ]; then
    mkdir -p "$ROOT/vendor/lib64"
    backup_once "vendor/lib64/libdisplay_buffer_vdi_impl.z.so"
    backup_once "vendor/lib64/libdisplay_composer_vdi_impl.z.so"
    cp -f "$PROJ/build/drivers/libdisplay_buffer_vdi_impl.z.so" "$ROOT/vendor/lib64/"
    cp -f "$PROJ/build/drivers/libdisplay_composer_vdi_impl.z.so" "$ROOT/vendor/lib64/"
    echo "[OK] Installed virtual display VDI drivers into vendor/lib64/"
fi

if [ -f "$PROJ/build/msh_netd" ]; then
    cp -f "$PROJ/build/msh_netd" "$ROOT/system/bin/msh_netd"
    chmod +x "$ROOT/system/bin/msh_netd"
    echo "[OK] Installed msh_netd into system/bin/"
fi

if [ -f "$PROJ/build/gles/libEGL_impl.so" ]; then
    for f in "$PROJ/build/gles/"*.so; do
        bn="$(basename "$f")"
        backup_once "system/lib64/$bn"
        cp -f "$f" "$ROOT/system/lib64/$bn"
    done
    echo "[OK] Installed Mesa virgl GLES libraries into system/lib64/"
fi

# 5. Optional: unhide AppGallery in bmsdb.db if already initialized
if [ "${UNHIDE_APPGALLERY:-0}" = "1" ] && [ -f "$ROOT/data/service/el1/public/bms/bundle_manager_service/bmsdb.db" ]; then
    python3 - "$ROOT/data/service/el1/public/bms/bundle_manager_service/bmsdb.db" <<'PY'
import sys, sqlite3, json
conn = sqlite3.connect(sys.argv[1])
row = conn.execute("SELECT value FROM installed_bundle WHERE key='com.huawei.hmsapp.appgallery'").fetchone()
if row:
    raw = row[0]
    is_bytes = isinstance(raw, bytes)
    d = json.loads(raw.decode('utf-8') if is_bytes else raw)
    d['baseApplicationInfo']['hideDesktopIcon'] = False
    val = json.dumps(d, separators=(',', ':'), ensure_ascii=False)
    conn.execute("UPDATE installed_bundle SET value=? WHERE key='com.huawei.hmsapp.appgallery'",
                 (val.encode('utf-8') if is_bytes else val,))
    conn.commit()
    print("[OK] Unhid com.huawei.hmsapp.appgallery in bmsdb.db")
conn.close()
PY
fi
