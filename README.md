<p align="center">
  <img src="resources/icons/FrameGrab-256.png" width="160" alt="FrameGrab logo">
</p>

# 帧取 FrameGrab

Windows 10/11 x64 视频截帧工具，使用 Rust 2024、egui/eframe 和动态链接的 LGPL libmpv。应用保持原生桌面进程，不使用 Electron、Chromium、Node.js UI、WebView 或 .NET UI。

> 当前重构分支以 Rust 为默认实现。原有 C++/Win32 实现暂时保留在 `src/`，可通过 `scripts/build-cpp.ps1` 构建，完成功能验收后再移除。

## 功能

- 拖放或打开本地视频。
- AVC / HEVC，以及 libmpv 支持的 MP4、MKV、MOV、TS、WebM 等容器。
- HDR / HLG / Dolby Vision 由 libmpv/libplacebo 解码；Windows HDR 显示器继续使用 D3D11 直通预览，截图统一输出兼容性优先的 SDR PNG/JPEG/WebP。
- 内嵌字幕检测、开关和轨道选择，支持文字字幕和 PGS 位图字幕。
- 单张截图、按数量自动均分、多自定义时间点截图；自定义点可预览。
- 输出目录可选择指定文件夹，或直接保存到源视频所在目录。
- 支持浅色、深色和跟随系统三种主题。
- 设置保存在 `%LocalAppData%\FrameGrab\settings.ini`。

## Rust 架构

- `crates/framegrab-core/`：时间、自动均分、文件名、设置模型等平台无关逻辑。
- `crates/framegrab-mpv/`：libmpv 动态加载、FFI 安全封装、播放命令和事件。
- `crates/framegrab-app/`：egui 界面、截图任务、字幕控制、平台预览窗口。
- `src/`：旧 C++/Win32 实现，作为迁移参考和临时回退。

更多结构说明见 `ARCHITECTURE.md`。

## 构建

环境要求：

- Windows 10/11 x64
- Rustup，默认使用 `stable-x86_64-pc-windows-gnu` 工具链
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
4. 生成 `release/portable` 和 `release/FrameGrab-1.0.3-portable.zip`。

可选构建 MSI：

```powershell
.\scripts\package.ps1
```

旧 C++ 实现：

```powershell
.\scripts\build-cpp.ps1 -BuildDir build-framegrab-cpp
```

## 跨平台状态

Rust 核心和 libmpv 封装已经与 Win32 UI 解耦。当前完成的是 Windows 预览窗口适配；Linux/X11、原生 Wayland 和 macOS 的预览表面仍需分别实现和验证。

## 合法性说明

应用主体动态加载 LGPL libmpv。参见 `release/portable/LICENSE.LGPL` 和 `release/portable/THIRD_PARTY_NOTICES.md`。Rust 依赖及其许可证记录在 `Cargo.lock` 和各依赖包中。
