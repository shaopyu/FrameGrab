<p align="center">
  <img src="resources/icons/FrameGrab-256.png" width="160" alt="FrameGrab logo">
</p>

# 帧取 FrameGrab

Windows 10/11 x64 原生视频截帧工具，使用 C++20、Win32、Direct2D/DirectWrite 和动态链接的 LGPL libmpv。

## 功能

- 拖放或打开本地视频。
- AVC / HEVC，以及 libmpv 支持的 MP4、MKV、MOV、TS、WebM 等容器。
- HDR / HLG / Dolby Vision 由 libmpv/libplacebo 解码；HDR 显示器可直通预览，截图输出为兼容性更好的 SDR PNG/JPEG/WebP。
- 内嵌字幕检测、开关和轨道选择，支持文字字幕和 PGS 位图字幕。
- 单张截图、按数量自动均分、多自定义时间点截图；自定义点可点击预览。
- 输出目录可选择指定文件夹，或直接保存到源视频所在目录。
- 支持浅色、深色和跟随系统三种主题；跟随系统时会响应 Windows 应用主题变化。
- 设置保存在 `%LocalAppData%\FrameGrab\settings.ini`。

## 已生成的发布物

- `release/portable`：免安装目录。
- `release/FrameGrab-1.0.1-portable.zip`：便携压缩包。
- `release/FrameGrab-1.0.1-x64-user.msi`：当前用户安装，无需管理员权限。
- `release/FrameGrab-1.0.1-x64-machine.msi`：所有用户安装，需要管理员权限。

## 构建

环境要求：

- Windows 10/11 x64
- WinLibs MinGW-w64（UCRT、POSIX）
- CMake、Ninja（WinLibs 已包含）
- 网络连接用于首次下载固定版本的 libmpv

```powershell
winget install BrechtSanders.WinLibs.POSIX.UCRT --scope user
.\scripts\build.ps1
```

`scripts\bootstrap.ps1` 会下载并校验 libmpv 0.42.0 x86_64 LGPL 包。

可选构建 MSI：

```powershell
.\scripts\package.ps1
```

## 合法性说明

应用主体使用动态链接的 LGPL libmpv。参见 `release/portable/LICENSE.LGPL` 和 `release/portable/THIRD_PARTY_NOTICES.md`。
