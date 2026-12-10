# FrameGrab 架构

## 目标

- 保持单进程原生桌面应用，不引入 WebView 或大型脚本运行时。
- libmpv 继续动态加载，允许替换同 ABI 的动态库。
- Windows 保留 D3D11 HDR 预览和 SDR 截图策略。
- 平台相关的窗口、文件对话框和主题检测与播放器、截图核心解耦。

## Workspace

### `framegrab-core`

不依赖窗口系统或 libmpv，包含：

- `format_time` / `parse_time`
- 自动均分公式 `duration × i / (N + 1)`
- 文件名清理和重名处理
- 设置模型及序列化
- 截图路径生成

### `framegrab-mpv`

- 通过 `libloading` 动态加载 `libmpv-2.dll`、`libmpv.so.2` 或 `libmpv.dylib`。
- 使用最小 C ABI 声明封装播放器，不静态链接 libmpv。
- 事件线程等待 `FILE_LOADED`、`END_FILE` 和 `SHUTDOWN`。
- 播放和截图线程通过跨线程安全的播放器句柄通信。

### `framegrab-app`

- egui/eframe 负责主窗口和设置界面。
- Windows 使用独立子窗口作为 libmpv 的 `wid` 预览表面。
- 截图线程执行精确 seek、帧就绪判断和 `screenshot-to-file`。
- 设置写入用户配置目录，默认输出目录为图片目录下的 `FrameGrab`。

## 平台适配边界

`preview.rs` 是当前主要平台边界：

- Windows：创建 Win32 子窗口，向 libmpv 传入 HWND。
- Linux：后续可使用 X11 子窗口作为首版；Wayland 需要单独设计 render API 或合成器表面。
- macOS：后续实现 NSView/libmpv 表面，并增加签名、公证和 Universal Binary 构建。

## 线程模型

```text
egui UI thread
  ├─ command calls -> libmpv C API
  ├─ events <- mpv event thread
  ├─ progress <- capture worker
  └─ preview resize -> platform preview surface
```

UI 线程不执行 seek 等待或批量截图；截图 worker 负责轮询 `seeking`、`time-pos` 和 `video-frame-info`，在确认目标帧稳定后才执行截图。
