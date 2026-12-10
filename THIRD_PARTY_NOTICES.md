# 第三方组件说明

## libmpv

FrameGrab 不静态链接 libmpv，运行时通过 `libloading` 动态加载。

### Windows

Windows 发布包使用官方 libmpv 0.42.0 x86_64 LGPL 构建中的 `libmpv-2.dll`。

### Linux

Linux 使用发行版提供的系统 libmpv，应用本身不随包分发 `libmpv.so`。动态加载顺序为：

1. `LIBMPV_PATH`
2. `libmpv.so.2`
3. `libmpv.so.1`
4. `libmpv.so`

Ubuntu 26.10 软件仓库提供 `libmpv2` / `libmpv-dev` 0.41.0，实际 SONAME 为 `libmpv.so.2`。

- 项目主页：https://github.com/mpv-player/mpv
- 许可证：LGPL-3.0-or-later（以发行版或随包 `LICENSE.LGPL` 为准）
- 用户可以在不修改应用主体的情况下替换同 ABI 版本的 libmpv。

## Rust 依赖

Rust 依赖由 `Cargo.lock` 固定。主要运行时依赖包括：

- eframe / egui / eframe glow / glow：MIT 或 Apache-2.0
- winit、glutin：MIT 或 Apache-2.0
- rfd、directories、crossbeam-channel、image：MIT 或 Apache-2.0
- libloading：ISC
- libc：MIT 或 Apache-2.0
- windows crate：MIT 或 Apache-2.0

各依赖的完整许可证文本可在其 crates.io 发布包中查看。

### winit 与 egui-winit 本地补丁

`vendor/winit` 基于 crates.io `winit` 0.30.13，许可证为 Apache-2.0。为补足上游 0.30 在原生 Wayland 下缺失的入站文件拖放，FrameGrab 接入了最小回移补丁；来源、基线提交和修改范围见 `vendor/winit/FRAMEGRAB_PATCH.md`。该副本只实现本地 `text/uri-list` 文件接收，不增加出站拖放功能。

`vendor/egui-winit` 基于 crates.io `egui-winit` 0.31.1，许可证为 MIT OR Apache-2.0。FrameGrab 从 `clipboard` feature 中移除会创建第二个 `wl_data_device` 的 `smithay-clipboard`，保留 `arboard` 文本剪贴板后端；原因和移除条件见 `vendor/egui-winit/FRAMEGRAB_PATCH.md`。

## 系统图形与窗口组件

Linux 版本运行时使用系统提供的 EGL、OpenGL、Wayland 和 XKB 组件。它们不随 FrameGrab 源码提交；安装和许可证由对应发行版软件包管理。

本应用不包含 Electron、Chromium、Node.js 或 .NET UI 运行时。
