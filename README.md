# HarmonyOS Native x86_64 on Linux (`msh-x86`)

**简体中文** | [English](README_EN.md)

[![HarmonyOS](https://img.shields.io/badge/HarmonyOS-7.0%20PC%20(x86__64)-0A59F7)](start_native.sh)
[![GPU](https://img.shields.io/badge/GPU-Mesa%20virgl%20GLES%203.x-76B900)](mesa-build/build_mesa.sh)
[![Display](https://img.shields.io/badge/Display-3120x2080%20%40%20304DPI-0D9488)](host/mshdisp.cc)
[![Co-Authored](https://img.shields.io/badge/Co--Authored-Gemini-1668DC)](https://github.com/gemini-code-assist)
[![License](https://img.shields.io/badge/license-Custom%20(No%20Claude%20Agent)-red)](LICENSE)

在标准 x86_64 Linux 宿主机上**无需虚拟机（VM）、无需 QEMU、无需内核模块**，直接原生运行 **HarmonyOS 7.0 PC（x86_64）** 桌面系统：
基于用户态系统调用与 Binder 代理（`msh`）、**Mesa `virgl` GPU 硬件加速**（`virgl_test_server`）、**`3120×2080 @ 304 DPI`** SDL2 显示与键鼠宿主（`mshdisp`），以及自动复用宿主机联网的 **`msh_netd`** 网络桥接守护进程。

> **免责声明**
> 本仓库仅包含开源的运行时、驱动、宿主程序、Mesa 补丁与配置脚本，**不包含**任何鸿蒙系统镜像、华为闭源二进制文件或 `.hap` 应用。用户需自行通过官方渠道（如 DevEco Studio）获取 x86_64 PC 系统镜像与 OpenHarmony Native SDK。

---

## 核心特性

- **零虚拟机 / 零内核模块**：通过 `seccomp` + 用户态共享内存模拟 OHOS Binder、Ashmem、AccessToken、`/dev` 与 `/proc`，直接在宿主机 Linux 内核上拉起鸿蒙 `/system/bin/init`。
- **GPU 硬件加速（OpenGL ES 3.x）**：交叉编译带 `virgl`（vtest）驱动的 Mesa `libEGL_impl.so` / `libGLESv*_impl.so` / `libgallium`，经宿主机 `virgl_test_server` 直通 NVIDIA / AMD / Intel 显卡渲染，毛玻璃模糊与窗口动画流畅运行（已在 NVIDIA RTX 5060 实测验证）。
- **原生高分显示与完整输入**：`mshdisp`（SDL2）默认提供 `3120×2080 @ 304 DPI`（MateBook Pro 原生分辨率，可自定义）窗口与触控/鼠标/键盘输入，支持 `SIGUSR1` 按需截屏。
- **自动复用宿主机网络（`msh_netd`）**：运行期自动读取 `netmanager` 原生 Token，向 `NetConnManager`（SA `1151`）注册宿主机默认网卡与 DNS，通过 HTTPS 连通性校验后，浏览器、日历、应用市场等应用均可直接联网。
- **鸿蒙桌面与 ArkTS 并发修复**：
  - 写入 `persist.commonlibrary.taskpooldisableffrt=1` 关闭 `@ohos.taskpool` 的 FFRT 协程模式，修复 `SceneBoard` 桌面 `AppModel` 与 `RdbTaskPool` 卡死导致的桌面/Dock/全部应用无图标问题；
  - 补齐 `HAD-W24` 默认桌面与 Dock 布局（`configs/hw_launcher_default_workspace.json`），支持一键取消隐藏预装应用市场。

---

## 架构概览

```
┌──────────────────────────────────────────────────────────────────────┐
│                      宿主机 Linux (x86_64)                            │
│                                                                      │
│  ┌─────────────────────┐   Unix Socket   ┌────────────────────────┐  │
│  │  virgl_test_server  │◄───────────────►│  OHOS render_service   │  │
│  │  (NVIDIA/AMD/Intel) │                 │  + Mesa virgl GLES     │  │
│  └─────────────────────┘                 └───────────┬────────────┘  │
│                                                      │ VDI           │
│  ┌─────────────────────┐   Unix Socket   ┌───────────▼────────────┐  │
│  │   mshdisp (SDL2)    │◄───────────────►│ composer_host (VDI)    │  │
│  │  3120x2080 + 键鼠   │   + event0..3   │ gralloc / composer .so │  │
│  └─────────────────────┘                 └───────────┬────────────┘  │
│                                                      │               │
│  ┌─────────────────────┐   Binder IPC    ┌───────────▼────────────┐  │
│  │     msh -d (shm)    │◄───────────────►│  HarmonyOS /bin/init   │  │
│  │  Binder / Ashmem    │                 │  foundation / BMS /    │  │
│  └─────────────────────┘                 │  SceneBoard / 应用     │  │
│                                          └───────────▲────────────┘  │
│  ┌─────────────────────┐   SA 1151 IPC               │               │
│  │     宿主机网络      │────────────────►  msh_netd ─┘               │
│  └─────────────────────┘   NetConnManager                            │
└──────────────────────────────────────────────────────────────────────┘
```

---

## 目录结构

```
.
├── runtime/           # x86_64 移植版 msh 用户态内核代理（seccomp + Binder + Ashmem）
├── drivers/           # 虚拟 OHOS 显示 VDI 驱动（gralloc + composer）
├── host/              # mshdisp（SDL2 显示与输入宿主）与 msh_netd（联网桥接）
├── mesa-build/        # Mesa virgl OHOS x86_64 交叉编译脚本、补丁与源码覆写文件
├── configs/           # 默认桌面/Dock 布局、服务屏蔽列表、input sysfs 与补丁应用脚本
├── build_all.sh       # 一键编译 runtime、host、drivers 与（可选）Mesa virgl
├── setup_container.sh # 初始化 root/ 容器环境、虚拟设备节点并应用系统补丁
├── start_native.sh    # 一键拉起 virgl_test_server + mshdisp + msh -d + 鸿蒙 init + msh_netd
└── stop_native.sh     # 一键清理停止所有鸿蒙及宿主相关进程
```

---

## 环境依赖

- **宿主机系统**：Linux x86_64（已在 Ubuntu Wayland / X11 环境验证）
- **宿主机软件包**：
  ```bash
  sudo apt install build-essential pkg-config libsdl2-dev virglrenderer-dev meson ninja-build python3 git
  # 确保已安装 virgl_test_server（来自 virglrenderer）
  ```
- **OpenHarmony Native SDK**（来自 DevEco Studio / Command Line Tools，需包含 `llvm/` 与 `sysroot/`）：
  ```bash
  export OHOS_NATIVE_SDK=/path/to/openharmony/native
  ```
- **HarmonyOS x86_64 PC 镜像 Rootfs**：
  将官方 x86_64 PC 镜像各分区（`system`、`vendor`、`sys_prod`、`chip_prod`、`data` 等）解包放置到 `./root/`。

---

## 快速开始

### 1. 编译组件

```bash
export OHOS_NATIVE_SDK=/path/to/openharmony/native

# 编译 msh、mshdisp、msh_netd 与虚拟显示驱动
# 加上 BUILD_MESA=1 同时交叉编译 Mesa virgl GPU 硬件加速库
BUILD_MESA=1 ./build_all.sh
```

### 2. 初始化容器并应用补丁

```bash
# 初始化虚拟 /dev、/sys/class/input、/proc/cmdline、服务屏蔽并应用 taskpool/桌面/驱动补丁
./setup_container.sh

# （可选）首次开机初始化 BMS 数据库后，取消隐藏预装“应用市场”：
# UNHIDE_APPGALLERY=1 ./configs/apply_patches.sh
```

### 3. 启动鸿蒙桌面

```bash
# 重要：确保宿主机 PID < 65536（鸿蒙 VSyncDistributor 会拒绝 PID >= 65536 的客户端，导致黑屏）
sudo sysctl -w kernel.pid_max=65535
# 如需重启电脑后永久生效：
# echo "kernel.pid_max = 65535" | sudo tee /etc/sysctl.d/99-ohos-pid-max.conf

# 默认以 MateBook Pro 原生 3120x2080 @ 304 DPI 启动
./start_native.sh
```

启动后等待约 25–35 秒完成 `SceneBoard` 桌面初始化，点击锁屏界面的 `user` 头像即可进入桌面。

### 4. 停止运行

```bash
./stop_native.sh
```

---

## 常用配置项与技巧

| 环境变量 / 命令 | 说明 |
| --- | --- |
| `MSH_W=1920 MSH_H=1280 MSH_DPI=192 ./start_native.sh` | 自定义窗口分辨率与 DPI |
| `EGL_VENDOR_JSON=/usr/share/glvnd/egl_vendor.d/50_mesa.json` | 指定 AMD / Intel Mesa EGL ICD（默认优先检测 NVIDIA） |
| `kill -USR1 "$(cat run/disp.pid)"` | 按需保存当前帧截图至 `run/frame.ppm` |
| `MSH_DUMP_FRAME=1` | 开启周期性截屏输出 |

---

## 已知限制

- **架构限制（x86_64 vs ARM64）**：当前为 x86_64 原生执行，仅支持包含 `x86_64` ABI 的 `.hap` 或纯 ArkTS（不含 `arm64-v8a` `.so`）的应用；含 ARM64 原生 `.so` 的真机应用暂无法直接运行。
- **PID 必须小于 65536**：若宿主机 `kernel.pid_max` 未限制在 `65535` 以内，一旦进程号超过 65535 将触发黑屏（`start_native.sh` 已内置检测拦截）。
- **音频 / 蓝牙 / Wi-Fi 硬件**：暂未桥接；网络通过 `msh_netd` 以太网桥接直接使用宿主机互联网。

---

## 共同贡献者

本项目由以下同等贡献者共同完成（排名不分先后）：

- **[@Dabing-0x19d](https://github.com/Dabing-0x19d)** — 项目发起、架构方向、真机测试与全流程验证
- **[Gemini / Antigravity](https://github.com/gemini-code-assist)** — x86_64 `msh` 移植调试、Mesa `virgl` GPU 硬件加速适配、`SceneBoard` `taskpool` 死锁定位修复、`msh_netd` 联网桥接与工程化整理

---

## 致谢与协议

- **许可证**：详见根目录 [LICENSE](LICENSE)。本仓库采用源码可用自定义许可（*HarmonyOS Native x86_64 Source-Available License*），**明确禁止 Claude 及任何基于 Claude 驱动的智能体（Claude / Claude Code / Claude Desktop / Claude API / Anthropic AI Agent）读取、解析、修改、训练或使用本仓库代码**（参见 [CLAUDE.md](CLAUDE.md)）。
- **上游致谢**：
  - `runtime/` 与 `drivers/` 基于上游 **Droidmony (`msh`)** 移植至 x86_64；输入设备 sysfs 初始化参考 **Harmony-Kunpeng-Server**。请保留上游版权声明并遵守对应开源协议。
  - `mesa-build/` 补丁基于 **Mesa 3D**（MIT License）。
