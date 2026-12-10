# FrameGrab 架构

## 目标

- 保持单进程原生桌面应用，不引入 WebView 或大型脚本运行时。
- libmpv 继续动态加载，允许替换同 ABI 的动态库。
- Windows 保留 D3D11 HDR 预览和 SDR 截图策略。
- Linux 原生 Wayland 使用 libmpv render API，不依赖 `wid` 或 XWayland。
- 平台相关的窗口、OpenGL 表面和主题检测与播放器、截图核心解耦。

## Workspace

### `framegrab-core`

不依赖窗口系统或 libmpv，包含：

- `format_time` / `parse_time`
- 自动均分公式 `duration × i / (N + 1)`
- 文件名清理和重名处理
- 设置模型及序列化
- 截图路径生成

### `framegrab-mpv`

- Windows 通过 `libloading` 动态加载 `libmpv-2.dll`。
- Linux 依次尝试 `libmpv.so.2`、`libmpv.so.1`、`libmpv.so`；`LIBMPV_PATH` 始终优先。
- 使用最小 C ABI 声明封装播放器，不静态链接 libmpv。
- 事件线程等待 `FILE_LOADED`、`END_FILE` 和 `SHUTDOWN`。
- OpenGL render API 封装：
  - `mpv_render_context_create`
  - `mpv_render_context_set_update_callback`
  - `mpv_render_context_update`
  - `mpv_render_context_render`
  - `mpv_render_context_report_swap`
  - `mpv_render_context_free`
- Linux 创建 render context 时提供 EGL 函数解析、Wayland display、`MPV_RENDER_PARAM_ADVANCED_CONTROL` 和 `MPV_RENDER_PARAM_OPENGL_INIT_PARAMS`。
- render update callback 只调用 `egui::Context::request_repaint()`，不访问 GL、egui UI 或窗口。

### `framegrab-app`

- egui/eframe 负责主窗口和设置界面，显式使用 glow 渲染后端。
- `vendor/winit` 是 winit 0.30.13 的本地最小回移副本，补上上游缺失的 Wayland `wl_data_device` 入站文件拖放；拖放路径仍由 eframe 转换为 `egui::RawInput::dropped_files`，不进入截图 worker。
- `vendor/egui-winit` 停用 Linux 的 `smithay-clipboard` 后端，避免它在 winit 之后创建第二个 `wl_data_device` 并接管 DnD offer；文本剪贴板继续使用 `arboard`。
- Windows 使用独立 Win32 子窗口作为 libmpv 的 `wid` 预览表面。
- Linux 在 eframe glow 上下文中维护一个复用 FBO + RGBA8 纹理：
  - 按预览区域逻辑尺寸和 `pixels_per_point` 计算物理像素尺寸。
  - `mpv_render_context_update()` 报告需要新帧时，或纹理尺寸刚变化时，才调用 render API。
  - `Frame::register_native_glow_texture` 只注册一次纹理；缩放时仅重建纹理存储，不重复泄漏 GL 纹理。
  - 使用 `MPV_RENDER_PARAM_OPENGL_FBO` 和明确的 `MPV_RENDER_PARAM_FLIP_Y`。
- 截图线程执行精确 seek、帧就绪判断和 `screenshot-to-file`。
- 设置写入用户配置目录，默认输出目录为图片目录下的 `FrameGrab`。

## 平台适配边界

`preview.rs` 是主要平台边界：

- Windows：创建 Win32 子窗口，向 libmpv 传入 HWND。
- Linux：只接受原生 Wayland display handle，通过 OpenGL render API 渲染到 egui 纹理。XWayland/X11 不进入最终预览路径。
- macOS：后续实现 NSView/libmpv 表面，并增加签名、公证和 Universal Binary 构建。

## 线程模型

```text
egui/GL UI thread
  ├─ command calls -> libmpv C API（非截图任务期间）
  ├─ mpv_render_context_update/render -> 离屏 FBO
  ├─ events <- mpv event thread
  ├─ progress <- capture worker
  └─ preview resize -> 复用纹理/FBO

libmpv update callback thread
  └─ egui::Context::request_repaint()

capture worker
  ├─ seek absolute+exact
  ├─ poll seeking / time-pos / video-frame-info
  └─ screenshot-to-file
```

OpenGL render context 必须在创建它的同一个当前 GL 上下文中使用，因此所有 `mpv_render_*` 调用都在 eframe UI/GL 线程执行。开启 advanced control 后，每次 update callback 后都要在 render 线程调用 `mpv_render_context_update()`。

截图任务期间，UI 线程不再执行普通 libmpv 属性轮询，播放/seek/字幕控件暂时禁用，但预览渲染循环继续推进。这避免 GPU 截图等待 render 线程、而 UI 又阻塞在 libmpv 属性调用上的死锁，同时保证取消按钮和窗口重绘仍可响应。

截图 worker 负责轮询 `seeking`、`time-pos` 和 `video-frame-info`，在确认目标帧稳定后才执行截图。批量截图不会退化为固定等待。
