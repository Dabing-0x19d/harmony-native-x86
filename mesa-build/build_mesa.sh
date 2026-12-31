#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$SCRIPT_DIR/.." && pwd)"

SDK="${OHOS_NATIVE_SDK:?Please set OHOS_NATIVE_SDK to your OpenHarmony native SDK path}"
MESA_SRC="${MESA_SRC:-/tmp/msh-mesa-build/mesa}"
W="${MESA_BUILD_DIR:-/tmp/msh-mesa-build}"
OUT="$PROJ/build/gles"
LLVM="$SDK/llvm/bin"
SYSROOT="$SDK/sysroot"

mkdir -p "$OUT" "$W/out"

if [ ! -d "$MESA_SRC/.git" ] && [ ! -f "$MESA_SRC/meson.build" ]; then
  echo "[INFO] Cloning Mesa main branch into $MESA_SRC ..."
  git clone --depth 1 https://gitlab.freedesktop.org/mesa/mesa.git "$MESA_SRC"
fi

# Overlay x86_64 OHOS + virgl_vtest compatibility files
echo "[INFO] Applying OHOS virgl overlay files..."
cp -a "$SCRIPT_DIR/overlay/." "$MESA_SRC/"

cat > "$W/cross.ini" <<EOF
[binaries]
c = ['$LLVM/clang', '--target=x86_64-linux-ohos', '--sysroot=$SYSROOT']
cpp = ['$LLVM/clang++', '--target=x86_64-linux-ohos', '--sysroot=$SYSROOT']
ar = '$LLVM/llvm-ar'
strip = '$LLVM/llvm-strip'
pkg-config = 'false'

[properties]
pkg_config_libdir = ['/nonexistent']

[built-in options]
c_args = ['-D_GNU_SOURCE', '-DMSH_OHOS', '-Wno-everything', '-O2']
cpp_args = ['-D_GNU_SOURCE', '-DMSH_OHOS', '-Wno-everything', '-O2']
c_link_args = ['-fuse-ld=lld', '-Wl,--undefined-version', '-Wl,--build-id=sha1', '-Wl,--error-limit=0']
cpp_link_args = ['-fuse-ld=lld', '-Wl,--undefined-version', '-Wl,--build-id=sha1', '-Wl,--error-limit=0']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

if [ ! -f "$W/out/build.ninja" ]; then
  meson setup "$W/out" "$MESA_SRC" \
    --cross-file "$W/cross.ini" \
    --wrap-mode=nodownload \
    -Dbuildtype=release \
    -Db_ndebug=true \
    -Dplatforms= \
    -Dvulkan-drivers= \
    -Dgallium-drivers=softpipe,virgl \
    -Dopengl=false \
    -Dgles1=enabled \
    -Dgles2=enabled \
    -Degl=enabled \
    -Dglx=disabled \
    -Dgbm=disabled \
    -Dglvnd=disabled \
    -Dllvm=disabled \
    -Dshader-cache=disabled \
    -Dzstd=disabled \
    -Dzlib=disabled \
    -Dexpat=disabled \
    -Dxmlconfig=disabled \
    -Dlibunwind=disabled \
    -Dvalgrind=disabled \
    -Dbuild-tests=false \
    -Dvideo-codecs= \
    -Dtools=
fi

GALLIUM_SO="$(find "$W/out/src/gallium/targets/dri" -maxdepth 1 -name 'libgallium-*.so' | head -n 1 || true)"
if [ -z "$GALLIUM_SO" ]; then
  GALLIUM_SO="src/gallium/targets/dri/libgallium-27.0.0-devel.so"
else
  GALLIUM_SO="${GALLIUM_SO#$W/out/}"
fi
A="src/mesa/glapi"

ninja -C "$W/out" -j"$(nproc)" \
  src/egl/libEGL.so.1.0.0 \
  "$GALLIUM_SO" \
  "$A/es1api/libGLESv1_CM.so.1.1.0" \
  "$A/es2api/libGLESv2.so.2.0.0"

GALLIUM_NAME="$(basename "$GALLIUM_SO")"
"$LLVM/llvm-objcopy" --strip-unneeded "$W/out/src/egl/libEGL.so.1.0.0" "$OUT/libEGL_impl.so"
"$LLVM/llvm-objcopy" --strip-unneeded "$W/out/$A/es1api/libGLESv1_CM.so.1.1.0" "$OUT/libGLESv1_impl.so"
"$LLVM/llvm-objcopy" --strip-unneeded "$W/out/$A/es2api/libGLESv2.so.2.0.0" "$OUT/libGLESv2_impl.so"
"$LLVM/llvm-objcopy" --strip-unneeded "$W/out/$A/es2api/libGLESv2.so.2.0.0" "$OUT/libGLESv3_impl.so"
"$LLVM/llvm-objcopy" --strip-unneeded "$W/out/$GALLIUM_SO" "$OUT/$GALLIUM_NAME"

echo "[OK] Built OHOS x86_64 virgl GLES libraries in $OUT"
ls -lh "$OUT"
