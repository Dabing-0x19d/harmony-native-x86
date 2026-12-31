#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$SCRIPT_DIR/.." && pwd)"

SDK="${OHOS_NATIVE_SDK:?Please set OHOS_NATIVE_SDK to your OpenHarmony native SDK path (containing llvm/ and sysroot/)}"
CLANG="$SDK/llvm/bin/clang++"
CC="$SDK/llvm/bin/clang"
LD="$SDK/llvm/bin/ld.lld"
SYS="$SDK/sysroot"
T="$PROJ/build/o/drivers"
O="$PROJ/build/drivers"
mkdir -p "$T" "$O"

cd "$SCRIPT_DIR"

# Minimal stub libs for HarmonyOS libhilog.so and libc++.so
mkstub() {
    local l="$1"; shift
    { printf '.text\n'; for y in "$@"; do printf '.globl %s\n.type %s,%%function\n%s: ret\n' "$y" "$y" "$y"; done; } > "$T/$l.s"
    "$CC" --target=x86_64-linux-ohos -c "$T/$l.s" -o "$T/$l.o"
    "$LD" -shared -soname "$l" "$T/$l.o" -o "$T/$l"
}
mkstub libhilog.so HiLogPrint
mkstub libc++.so _Znwm _ZdlPv

F="--target=x86_64-linux-ohos --sysroot=$SYS -I. -O2 -fPIC -fno-exceptions -fno-rtti -fno-stack-protector -fno-threadsafe-statics -fno-sized-deallocation -fvisibility=hidden -std=c++20 -DSYSTEM_NEW -Wall -Wno-unused-parameter"

"$CLANG" $F -c gralloc.cc -o "$T/gralloc.o"
"$LD" -shared -Bsymbolic -soname libdisplay_buffer_vdi_impl.z.so --no-undefined \
    "$T/gralloc.o" "$T/libhilog.so" "$T/libc++.so" "$SYS/usr/lib/x86_64-linux-ohos/libc.so" \
    -o "$O/libdisplay_buffer_vdi_impl.z.so"

"$CLANG" $F -c composer.cc -o "$T/composer.o"
"$LD" -shared -Bsymbolic -soname libdisplay_composer_vdi_impl.z.so --no-undefined \
    "$T/composer.o" "$T/libhilog.so" "$T/libc++.so" "$SYS/usr/lib/x86_64-linux-ohos/libc.so" \
    -o "$O/libdisplay_composer_vdi_impl.z.so"

ls -lh "$O/"*.so
