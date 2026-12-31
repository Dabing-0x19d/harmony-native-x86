# HarmonyOS Native x86_64 on Linux (`msh-x86`)

Run **HarmonyOS PC (x86_64)** natively on standard Linux **without a VM, QEMU, or kernel modules**, powered by user-space syscall/Binder emulation (`msh`), native **GPU hardware acceleration** (`Mesa virgl` + `virgl_test_server`), **3120×2080 @ 304 DPI** SDL2 display/input hosting (`mshdisp`), and automatic host internet bridging (`msh_netd`).

> **Disclaimer / 免责声明**
> This repository contains **only open-source host/runtime/driver code, Mesa patches, and setup scripts**. It does **NOT** include any HarmonyOS system images, proprietary Huawei binaries, or `.hap` applications. Users must obtain the official x86_64 PC system image and OpenHarmony Native SDK themselves (e.g., via DevEco Studio).

---

## Features / 核心特性

- **Zero VM / Zero Kernel Module**：基于 `seccomp` + 用户态共享内存模拟 OHOS Binder、Ashmem、AccessToken、`/dev` 与 `/proc`，直接把鸿蒙 `/system/bin/init` 拉起在宿主机 Linux 内核上。
- **GPU 硬件加速（OpenGL ES 3.x）**：交叉编译带 `virgl`（vtest）驱动的 Mesa `libEGL_impl.so` / `libGLESv*_impl.so` / `libgallium`，经由宿主机 `virgl_test_server` 直通 NVIDIA / AMD / Intel GPU 渲染，桌面模糊与动画流畅运行。
- **原生高分显示与键鼠输入**：`mshdisp`（SDL2）默认提供 `3120×2080 @ 304 DPI`（MateBook Pro 原生分辨率，可通过环境变量自定义）窗口、实时触控/鼠标/键盘输入，支持 `SIGUSR1` 按需截屏。
- **自动宿主联网（`msh_netd`）**：动态读取 `netmanager` 原生 Token，向 `NetConnManager`（SA `1151`）注册宿主默认网卡与 DNS，通过 HTTPS 连通性检测，浏览器、日历、应用市场等直接复用宿主机网络。
- **鸿蒙桌面与 ArkTS 并发修复**：
  - `persist.commonlibrary.taskpooldisableffrt=1`：关闭 `@ohos.taskpool` 的 FFRT 协程模式，解决 `SceneBoard` 桌面 `AppModel` 与 `RdbTaskPool` 卡死导致桌面/Dock 无图标的问题；
  - 补齐 `HAD-W24` 默认桌面与 Dock 布局（`configs/hw_launcher_default_workspace.json`）。

---

## Architecture / 架构概览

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

## Directory Layout / 目录结构

```
.
├── runtime/          # x86_64 msh user-space kernel surrogate (seccomp + Binder + Ashmem)
├── drivers/          # Virtual OHOS display VDI drivers (gralloc + composer)
├── host/             # mshdisp (SDL2 display/input host) & msh_netd (NetConnManager bridge)
├── mesa-build/       # Mesa virgl OHOS x86_64 cross-build script, patch & overlay
├── configs/          # Default desktop/Dock workspace, service mask list, input sysfs & patch script
├── build_all.sh      # Build runtime, host tools, drivers, and (optionally) Mesa virgl
├── setup_container.sh# Prepare root/ container layout, fake sysfs/proc, and apply patches
├── start_native.sh   # Launch virgl_test_server + mshdisp + msh -d + HarmonyOS init + msh_netd
└── stop_native.sh    # Cleanly stop all HarmonyOS & host processes
```

---

## Prerequisites / 环境依赖

- **Host OS**: Linux x86_64 (tested on Ubuntu with Wayland/X11)
- **Host Packages**:
  ```bash
  sudo apt install build-essential pkg-config libsdl2-dev virglrenderer-dev meson ninja-build python3 git
  # Ensure `virgl_test_server` is installed (from virglrenderer)
  ```
- **OpenHarmony Native SDK** (from DevEco Studio / Command Line Tools, containing `llvm/` and `sysroot/`):
  ```bash
  export OHOS_NATIVE_SDK=/path/to/openharmony/native
  ```
- **HarmonyOS x86_64 PC Rootfs**:
  Unpack your official x86_64 PC image partitions (`system`, `vendor`, `sys_prod`, `chip_prod`, `data`, etc.) into `./root/`.

---

## Quick Start / 快速开始

### 1. Build Components / 编译组件

```bash
export OHOS_NATIVE_SDK=/path/to/openharmony/native

# Build msh, mshdisp, msh_netd, and display VDI drivers
# Add BUILD_MESA=1 to also cross-compile Mesa virgl GPU libraries
BUILD_MESA=1 ./build_all.sh
```

### 2. Initialize Container & Apply Patches / 初始化容器并应用补丁

```bash
# Prepare virtual /dev, /sys/class/input, /proc/cmdline, service masks, and apply patches
./setup_container.sh

# (Optional) Unhide preinstalled AppGallery on desktop/Dock after first boot:
# UNHIDE_APPGALLERY=1 ./configs/apply_patches.sh
```

### 3. Launch HarmonyOS / 启动鸿蒙桌面

```bash
# Optional: ensure PID stays < 65536 (required by HarmonyOS VSyncDistributor)
sudo sysctl -w kernel.pid_max=65535

# Launch at default MateBook Pro 3120x2080 @ 304 DPI (or override MSH_W/MSH_H/MSH_DPI)
./start_native.sh
```

Wait ~25–35 seconds for `SceneBoard` to initialize, then click the `user` avatar on the lock screen to enter the desktop.

### 4. Stop HarmonyOS / 停止运行

```bash
./stop_native.sh
```

### Useful Runtime Options / 常用环境变量与技巧

| Variable / Action | Description |
| --- | --- |
| `MSH_W=1920 MSH_H=1280 MSH_DPI=192 ./start_native.sh` | Custom window resolution and DPI |
| `EGL_VENDOR_JSON=/usr/share/glvnd/egl_vendor.d/50_mesa.json` | Select AMD/Intel Mesa EGL ICD instead of NVIDIA |
| `kill -USR1 "$(cat run/disp.pid)"` | Save an on-demand screenshot to `run/frame.ppm` |
| `MSH_DUMP_FRAME=1` | Enable periodic frame dumps to `run/frame.ppm` |

---

## Known Limitations / 已知限制

- **Architecture (x86_64 vs ARM64)**: Only x86_64-native `.hap` packages or pure-ArkTS `.hap` packages (without `arm64-v8a` `.so` libraries) can run directly without an ARM64 binary translator.
- **PID < 65536**: HarmonyOS `VSyncDistributor` rejects client PIDs ≥ 65536. Set `sudo sysctl -w kernel.pid_max=65535` if your host PID counter is high.
- **Audio / Bluetooth / Wi-Fi Hardware**: Not yet bridged; internet works via `msh_netd` Ethernet bridge using the host network stack.

---

## Credits & License / 致谢与协议

- `runtime/` & `drivers/` are ported to x86_64 from **Droidmony (`msh`)**; input sysfs setup references **Harmony-Kunpeng-Server**. Please preserve upstream copyright notices and license terms.
- `mesa-build/` patches apply to **Mesa 3D** (MIT License).
