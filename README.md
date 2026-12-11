<p align="center">
  <img src="resources/icons/FrameGrab-256.png" width="160" alt="FrameGrab logo">
</p>

# 帧取 FrameGrab

Windows 10/11 x64 与 Linux 视频截帧工具，使用 Rust 2024、egui/eframe 和动态加载的 LGPL libmpv。应用保持原生桌面进程，不使用 Electron、Chromium、Node.js UI、WebView 或 .NET UI。

> Windows 默认使用 Win32 子窗口 + libmpv `wid` + D3D11。Linux 使用 libmpv render API + egui glow 离屏纹理，在原生 Wayland（GNOME）会话中无需 XWayland。

## 界面预览

<p align="center">
  <img src="docs/screenshots/framegrab-main-window.png" alt="FrameGrab 主界面：视频预览、字幕与截图设置" width="1200">
</p>

主界面集中展示视频预览、播放控制、内嵌字幕、输出目录以及单张和批量截图设置。

## 功能

- 拖放或打开本地视频。
- AVC / HEVC，以及 libmpv 支持的 MP4、MKV、MOV、TS、WebM 等容器。
- HDR / HLG / Dolby Vision 由 libmpv/libplacebo 解码；Windows HDR 显示器继续使用 D3D11 直通预览，Linux 使用 OpenGL render API。截图统一输出兼容性优先的 8-bit SDR PNG/JPEG/WebP，不携带 HDR 色彩标签。
- 内嵌字幕检测、开关和轨道选择，支持文字字幕和 PGS 位图字幕。
- 单张截图、按数量自动均分、多自定义时间点截图；自定义点可预览。
- 输出目录可选择指定文件夹，或直接保存到源视频所在目录。
- 支持浅色、深色和跟随系统三种主题。
- 设置文件：
  - Windows：`%LocalAppData%\FrameGrab\settings.ini`
  - Linux：`$XDG_CONFIG_HOME/FrameGrab/settings.ini`，通常为 `~/.config/FrameGrab/settings.ini`

## Rust 架构

- `crates/framegrab-core/`：时间、自动均分、文件名、设置模型等平台无关逻辑。
- `crates/framegrab-mpv/`：libmpv 动态加载、FFI 安全封装、播放命令、事件和 OpenGL render API。
- `crates/framegrab-app/`：egui 界面、截图任务、字幕控制、平台预览层。

更多结构说明见 `ARCHITECTURE.md`。

## Windows 构建

环境要求：

- Windows 10/11 x64
- Rustup，交叉构建工具链 `stable-x86_64-pc-windows-gnu`
- WinLibs MinGW-w64 UCRT/POSIX
- PowerShell 7

```powershell
winget install Rustlang.Rustup --scope user
winget install BrechtSanders.WinLibs.POSIX.UCRT --scope user
.\scripts\build.ps1
```

脚本会：

1. 下载并校验 libmpv 0.42.0 x86_64 LGPL 包。
2. 构建 Rust release 可执行文件。
3. 运行 workspace 单元测试。
4. 生成 `release/portable` 和 `release/FrameGrab-1.0.5-portable.zip`。

可选构建 MSI：

```powershell
.\scripts\package.ps1
```

## Linux（Ubuntu 26.10 / GNOME Wayland）构建

当前 Linux 预览只在原生 Wayland 会话中启用。应用会检查窗口的 Wayland display handle；X11/XWayland 不作为最终预览方案。

`winit` 0.30.13 上游尚未实现 Wayland `wl_data_device` 文件拖放，因此 workspace 通过 `vendor/winit` 接入本地回移补丁，从文件管理器拖入中文、空格或长路径视频时仍走原生 Wayland 事件。`vendor/egui-winit` 同时停用会创建第二个 data device 并抢占拖放的 `smithay-clipboard` 后端，文本剪贴板保留 `arboard` 后端。两个补丁的来源和升级移除条件分别见对应目录下的 `FRAMEGRAB_PATCH.md`。

Ubuntu 26.10 实际软件包名称与版本经 `apt-cache policy` 核对：

```bash
sudo apt update
sudo apt install -y \
  build-essential pkg-config cmake ninja-build git \
  libmpv2 libmpv-dev \
  libxkbcommon-dev libwayland-dev wayland-protocols \
  libx11-dev libx11-xcb-dev libxcb1-dev libxcb-render0-dev \
  libxcb-shape0-dev libxcb-xfixes0-dev \
  libegl1-mesa-dev libgl1-mesa-dev
```

安装 Rust stable 与检查组件：

```bash
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh
source "$HOME/.cargo/env"
rustup default stable
rustup component add rustfmt clippy
```

启动前确认原生 Wayland 与 libmpv SONAME：

```bash
echo "$XDG_SESSION_TYPE"          # 应输出 wayland
ldconfig -p | grep libmpv         # 应找到 libmpv.so.2（或其他兼容 SONAME）
```

构建和检查：

```bash
cargo fmt --all -- --check
cargo clippy --workspace --all-targets -- -D warnings
cargo test --workspace --locked
cargo build --release -p framegrab-app
```

运行：

```bash
cargo run --release -p framegrab-app -- "/path/to/video.mkv"
```

动态库查找顺序：

1. `LIBMPV_PATH`
2. 可执行文件目录中的 `libmpv.so.2`、`libmpv.so.1`、`libmpv.so`
3. 系统动态加载器中的 `libmpv.so.2`、`libmpv.so.1`、`libmpv.so`

Ubuntu 26.10 仓库采用 libmpv 0.41 / `libmpv.so.2`；Windows 发布包继续使用项目 pin 的 libmpv 0.42。应用不静态链接，也不提交系统 `libmpv.so`。

## 跨平台状态

- Windows 10/11：保留 Win32 子窗口、`wid` 和 D3D11 预览方案。
- Linux：已实现原生 Wayland + OpenGL render API + egui glow 纹理预览；不支持原生 Wayland 时直接给出中文错误，不回退到 XWayland。
- macOS：仅保留未来 NSView/libmpv 表面适配边界，尚未实现。

## 合法性说明

应用主体动态加载 LGPL libmpv。Windows 随包 LGPL 文本见 `release/portable/LICENSE.LGPL` 和 `release/portable/THIRD_PARTY_NOTICES.md`。Linux 使用系统安装的 libmpv；Rust 依赖及其许可证记录在 `Cargo.lock` 和各依赖包中。
