#!/usr/bin/env bash
# Fix missing /sys/dev/char/13:64..67 and /sys/devices/virtual/input/input0..3
# so HarmonyOS multimodalinput (libinput-third-mmi.z.so) recognizes all 4 virtual
# input devices (touchscreen, keys, keyboard, mouse).
set -euo pipefail

CONTAINER="${1:-/opt/padmony/container}"
ROOT="$CONTAINER/root"

if [ ! -d "$ROOT/sys" ]; then
  echo "[ERROR] Container root not found at: $ROOT" >&2
  exit 1
fi

mkdir -p "$ROOT/sys/dev/char" "$ROOT/sys/class/input"

setup_input() {
  local idx="$1" minor="$2" name="$3" phys="$4" ev="$5" key="$6" abs="$7" rel="$8" prop="$9" idtags="${10}"
  local idir="$ROOT/sys/devices/virtual/input/input${idx}"
  local edir="$idir/event${idx}"
  mkdir -p "$idir/capabilities" "$idir/id" "$edir"

  printf '%s\n' "$name" > "$idir/name"
  printf '%s\n' "$phys" > "$idir/phys"
  printf '0003\n' > "$idir/id/bustype"
  printf '18d1\n' > "$idir/id/vendor"
  printf '000%s\n' "$idx" > "$idir/id/product"
  printf '0100\n' > "$idir/id/version"
  printf '%s\n' "$ev" > "$idir/capabilities/ev"
  printf '%s\n' "$key" > "$idir/capabilities/key"
  printf '%s\n' "$abs" > "$idir/capabilities/abs"
  printf '%s\n' "$rel" > "$idir/capabilities/rel"
  printf '%s\n' "$prop" > "$idir/capabilities/prop"
  for f in sw led snd ff msc; do
    printf '0\n' > "$idir/capabilities/$f"
  done
  printf '%s\n' "$prop" > "$idir/properties"

  cat > "$idir/uevent" <<UEV
PRODUCT=3/18d1/${idx}/100
NAME="${name}"
PHYS="${phys}"
PROP=${prop}
EV=${ev}
KEY=${key}
ABS=${abs}
REL=${rel}
SUBSYSTEM=input
${idtags}
UEV
  ln -sfn "../../../class/input" "$idir/subsystem"

  printf '13:%s\n' "$minor" > "$edir/dev"
  cat > "$edir/uevent" <<UEV
MAJOR=13
MINOR=${minor}
DEVNAME=input/event${idx}
SUBSYSTEM=input
${idtags}
UEV
  ln -sfn "../../../../class/input" "$edir/subsystem"
  ln -sfn "../../input${idx}" "$edir/device"

  ln -sfn "../../devices/virtual/input/input${idx}/event${idx}" "$ROOT/sys/dev/char/13:${minor}"
  ln -sfn "../../devices/virtual/input/input${idx}" "$ROOT/sys/class/input/input${idx}"
  ln -sfn "../../devices/virtual/input/input${idx}/event${idx}" "$ROOT/sys/class/input/event${idx}"
}

setup_input 0 64 "msh touch screen" "msh/input0" "b" "400 0 0 0 0 0" "260800000000003" "0" "2" $'ID_INPUT=1\nID_INPUT_TOUCHSCREEN=1'
setup_input 1 65 "msh keys"         "msh/input1" "3" "10000000000000 0" "0" "0" "0" $'ID_INPUT=1\nID_INPUT_KEY=1'
setup_input 2 66 "msh keyboard"     "msh/input2" "3" "ffffffffffffffff ffffffffffffffff ffffffffffffffff fffffffe" "0" "0" "0" $'ID_INPUT=1\nID_INPUT_KEY=1\nID_INPUT_KEYBOARD=1'
setup_input 3 67 "msh mouse"        "msh/input3" "7" "70000 0 0 0 0" "0" "103" "0" $'ID_INPUT=1\nID_INPUT_MOUSE=1'

echo "[OK] Created virtual input sysfs nodes under $ROOT/sys/dev/char/13:64..67"
ls -la "$ROOT/sys/dev/char/"
