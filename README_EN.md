# HarmonyOS Native x86_64 on Linux (`msh-x86`)

[简体中文](README.md) | **English**

[![HarmonyOS](https://img.shields.io/badge/HarmonyOS-7.0%20PC%20(x86__64)-0A59F7)](start_native.sh)
[![GPU](https://img.shields.io/badge/GPU-Mesa%20virgl%20GLES%203.x-76B900)](mesa-build/build_mesa.sh)
[![Display](https://img.shields.io/badge/Display-3120x2080%20%40%20304DPI-0D9488)](host/mshdisp.cc)
[![Co-Authored](https://img.shields.io/badge/Co--Authored-Gemini-1668DC)](https://github.com/gemini-code-assist)
[![License](https://img.shields.io/badge/license-Custom%20(No%20Claude%20Agent)-red)](LICENSE)

Run **HarmonyOS 7.0 PC (x86_64)** natively on a standard x86_64 Linux host **without a VM, QEMU, or kernel modules**, powered by user-space syscall/Binder emulation (`msh`), **Mesa `virgl` GPU hardware acceleration** (`virgl_test_server`), a **`3120×2080 @ 304 DPI`** SDL2 display/input host (`mshdisp`), and an automatic host internet bridge (`msh_netd`).

> **Disclaimer**
> This repository contains **only open-source runtime, driver, host, Mesa patch, and setup scripts**. It does **NOT** include any HarmonyOS system images, proprietary Huawei binaries, or `.hap` applications. Users must obtain the official x86_64 PC system image and OpenHarmony Native SDK themselves (e.g., via DevEco Studio).

---

## Key Features

- **Zero VM / Zero Kernel Module**: Emulates OHOS Binder, Ashmem, AccessToken, `/dev`, and `/proc` in user space via `seccomp` + shared memory, booting HarmonyOS `/system/bin/init` directly on the host Linux kernel.
- **GPU Hardware Acceleration (OpenGL ES 3.x)**: Cross-compiles Mesa `libEGL_impl.so` / `libGLESv*_impl.so` / `libgallium` with the `virgl` (vtest) driver and forwards rendering to the host GPU (NVIDIA / AMD / Intel) via `virgl_test_server`, enabling smooth frosted-glass blur and desktop animations (verified on NVIDIA RTX 5060).
- **Native HiDPI Display & Input**: `mshdisp` (SDL2) defaults to `3120×2080 @ 304 DPI` (native MateBook Pro resolution, configurable via env vars) with live touch/mouse/keyboard input and on-demand `SIGUSR1` frame capture.
- **Automatic Host Internet Bridging (`msh_netd`)**: Dynamically resolves `netmanager`'s native access token from `nativetoken.json`, registers the host's active interface and DNS servers with `NetConnManager` (SA `1151`), passes HTTPS connectivity validation, and brings Browser, Calendar, AppGallery, and system apps online automatically.
- **Desktop & ArkTS Concurrency Fixes**:
  - Persists `persist.commonlibrary.taskpooldisableffrt=1` to disable FFRT coroutines in `@ohos.taskpool`, fixing the `SceneBoard` `AppModel` / `RdbTaskPool` hang that caused empty Desktop, Dock, and AppCenter views.
  - Supplies the default `HAD-W24` Desktop & Dock layout (`configs/hw_launcher_default_workspace.json`) and an optional one-flag helper to unhide preinstalled AppGallery.

---

## Architecture

```
┌──────────────────────────────────────────────────────────────────────┐
│                      Host Linux (x86_64)                             │
│                                                                      │
│  ┌─────────────────────┐   Unix Socket   ┌────────────────────────┐  │
│  │  virgl_test_server  │◄───────────────►│  OHOS render_service   │  │
│  │  (NVIDIA/AMD/Intel) │                 │  + Mesa virgl GLES     │  │
│  └─────────────────────┘                 └───────────┬────────────┘  │
│                                                      │ VDI           │
│  ┌─────────────────────┐   Unix Socket   ┌───────────▼────────────┐  │
│  │   mshdisp (SDL2)    │◄───────────────►│ composer_host (VDI)    │  │
│  │  3120x2080 + Input  │   + event0..3   │ gralloc / composer .so │  │
│  └─────────────────────┘                 └───────────┬────────────┘  │
│                                                      │               │
│  ┌─────────────────────┐   Binder IPC    ┌───────────▼────────────┐  │
│  │     msh -d (shm)    │◄───────────────►│  HarmonyOS /bin/init   │  │
│  │  Binder / Ashmem    │                 │  foundation / BMS /    │  │
│  └─────────────────────┘                 │  SceneBoard / Apps     │  │
│                                          └───────────▲────────────┘  │
│  ┌─────────────────────┐   SA 1151 IPC               │               │
│  │   Host Network      │────────────────►  msh_netd ─┘               │
│  └─────────────────────┘   NetConnManager                            │
└──────────────────────────────────────────────────────────────────────┘
```

---

## Directory Layout

```
.
├── runtime/           # x86_64 msh user-space kernel surrogate (seccomp + Binder + Ashmem)
├── drivers/           # Virtual OHOS display VDI drivers (gralloc + composer)
├── host/              # mshdisp (SDL2 display/input host) & msh_netd (NetConnManager bridge)
├── mesa-build/        # Mesa virgl OHOS x86_64 cross-build script, patch & overlay
├── configs/           # Default Desktop/Dock workspace, service mask list, input sysfs & patch script
├── build_all.sh       # Build runtime, host tools, VDI drivers, and (optionally) Mesa virgl
├── setup_container.sh # Prepare root/ container layout, virtual sysfs/proc, and apply patches
├── start_native.sh    # Launch virgl_test_server + mshdisp + msh -d + HarmonyOS init + msh_netd
└── stop_native.sh     # Cleanly stop all HarmonyOS & host processes
```

---

## Prerequisites

- **Host OS**: Linux x86_64 (tested on Ubuntu Wayland / X11)
- **Host Packages**:
  ```bash
  sudo apt install build-essential pkg-config libsdl2-dev virglrenderer-dev meson ninja-build python3 git
  # Ensure `virgl_test_server` (from virglrenderer) is installed
  ```
- **OpenHarmony Native SDK** (from DevEco Studio / Command Line Tools, containing `llvm/` and `sysroot/`):
  ```bash
  export OHOS_NATIVE_SDK=/path/to/openharmony/native
  ```
- **HarmonyOS x86_64 PC Rootfs**:
  Unpack your official x86_64 PC image partitions (`system`, `vendor`, `sys_prod`, `chip_prod`, `data`, etc.) into `./root/`.

---

## Quick Start

### 1. Build Components

```bash
export OHOS_NATIVE_SDK=/path/to/openharmony/native

# Build msh, mshdisp, msh_netd, and display VDI drivers
# Add BUILD_MESA=1 to also cross-compile Mesa virgl GPU libraries
BUILD_MESA=1 ./build_all.sh
```

### 2. Initialize Container & Apply Patches

```bash
# Prepare virtual /dev, /sys/class/input, /proc/cmdline, service masks, and apply patches
./setup_container.sh

# (Optional) Unhide preinstalled AppGallery on Desktop/Dock after first boot:
# UNHIDE_APPGALLERY=1 ./configs/apply_patches.sh
```

### 3. Launch HarmonyOS Desktop

```bash
# Important: keep host PID < 65536 (HarmonyOS VSyncDistributor rejects PID >= 65536, causing a black screen)
sudo sysctl -w kernel.pid_max=65535
# To persist across host reboots:
# echo "kernel.pid_max = 65535" | sudo tee /etc/sysctl.d/99-ohos-pid-max.conf

# Launch at default MateBook Pro 3120x2080 @ 304 DPI
./start_native.sh
```

Wait ~25–35 seconds for `SceneBoard` to finish initializing, then click the `user` avatar on the lock screen to enter the desktop.

### 4. Stop HarmonyOS

```bash
./stop_native.sh
```

---

## Runtime Options & Tips

| Environment Variable / Command | Description |
| --- | --- |
| `MSH_W=1920 MSH_H=1280 MSH_DPI=192 ./start_native.sh` | Custom window resolution and DPI |
| `EGL_VENDOR_JSON=/usr/share/glvnd/egl_vendor.d/50_mesa.json` | Select AMD/Intel Mesa EGL ICD (auto-detects NVIDIA by default) |
| `kill -USR1 "$(cat run/disp.pid)"` | Save an on-demand screenshot to `run/frame.ppm` |
| `MSH_DUMP_FRAME=1` | Enable periodic frame dumps to `run/frame.ppm` |

---

## Known Limitations

- **Architecture (x86_64 vs ARM64)**: Runs x86_64-native `.hap` packages and pure-ArkTS `.hap` packages (without `arm64-v8a` `.so` libraries). ARM64 native apps require an ARM64 binary translator.
- **PID < 65536**: HarmonyOS `VSyncDistributor` rejects client PIDs ≥ 65536; `start_native.sh` checks and guards against this automatically.
- **Audio / Bluetooth / Wi-Fi Hardware**: Not yet bridged; internet works via `msh_netd` Ethernet bridge using the host network stack.

---

## Co-Contributors

Equal co-contributors (in no particular order):

- **[@Dabing-0x19d](https://github.com/Dabing-0x19d)** — Project creator, architecture direction, device testing, and end-to-end validation
- **[Gemini / Antigravity](https://github.com/gemini-code-assist)** — x86_64 `msh` porting & debugging, Mesa `virgl` GPU acceleration, `SceneBoard` `taskpool` hang diagnosis & fix, `msh_netd` network bridge, and repository packaging

---

## Credits & License

- **License**: See [`LICENSE`](LICENSE). This repository uses a custom Source-Available License that **explicitly prohibits Claude and any Claude-powered AI agents (Claude / Claude Code / Claude Desktop / Claude API / Anthropic AI Agent)** from reading, parsing, modifying, training on, or using this codebase (see [`CLAUDE.md`](CLAUDE.md)).
- **Upstream Credits**:
  - `runtime/` and `drivers/` are ported to x86_64 from **Droidmony (`msh`)**; input sysfs setup references **Harmony-Kunpeng-Server**. Please preserve upstream copyright notices and license terms.
  - `mesa-build/` patches apply to **Mesa 3D** (MIT License).
