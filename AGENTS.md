# AGENTS.md

本文件适用于仓库根目录及其所有子目录。开始修改前先阅读本文件；若子目录中存在更具体的 `AGENTS.md`，以更具体的文件为准。

## 项目定位

FrameGrab 是 Windows 10/11 x64 与 Linux 视频自动截图工具；当前 Linux 验收平台为 Ubuntu 26.10、GNOME 原生 Wayland。

- 默认实现使用 Rust 2024、egui/eframe 和动态加载的 LGPL libmpv；Windows 发布包使用 0.42，Linux 使用系统 libmpv SONAME。
- 旧 C++20/Win32/Direct2D 实现保留在 `src/`，作为迁移参考和临时回退。
- 不使用 Electron、Chromium、Node.js UI、WebView 或 .NET UI。
- 优先保证交互响应、Unicode 路径正确和可发布性，同时控制安装包体积。
- Windows HDR/Dolby Vision 通过 D3D11 直通预览；Linux 通过 libmpv OpenGL render API 预览。截图统一输出兼容性优先的 8-bit sRGB SDR 图片，不得携带 HDR 色彩标签。
- 支持嵌入字幕轨选择、单张截图、按数量自动均分截图和自定义时间点截图。

## 代码结构

- `crates/framegrab-core/`：平台无关的时间、路径、设置和自动均分逻辑。
- `crates/framegrab-mpv/`：libmpv 动态加载、FFI、命令和事件封装。
- `crates/framegrab-app/`：Rust 主程序、egui UI、截图任务和平台预览表面。
- `src/`、`tests/`、`CMakeLists.txt`：旧 C++/Win32 实现及其测试，非默认构建路径。
- `resources/`：Windows 资源、Logo 源图和生成后的图标。
- `vendor/winit/`：winit 0.30.13 的本地 Wayland 文件拖放回移补丁，包含 Apache-2.0 许可证和来源说明；升级到上游已支持 Wayland DnD 的版本后移除。
- `vendor/egui-winit/`：本地停用会抢占 Wayland DnD 的 `smithay-clipboard` 后端，保留 `arboard` 文本剪贴板；升级到不创建冲突 data device 的上游版本后移除。
- `scripts/`：依赖下载、Rust/C++ 构建、图标生成和 MSI 打包脚本。
- `packaging/`：当前用户和所有用户两个 WiX 安装包定义。
- `third_party/`、`build-*/`、`target/`、`tools/`、`release/portable/`、ZIP/MSI：本地生成或下载内容，不应提交。

## 构建与测试

环境要求：

- Windows 10/11 x64 或 Ubuntu 26.10 x64
- Rustup stable；Windows 构建使用 `stable-x86_64-pc-windows-gnu`
- Windows 需要 WinLibs MinGW-w64 UCRT/POSIX 和 PowerShell 7
- Linux 需要 `build-essential pkg-config`、EGL/GL、Wayland/X11 开发包和系统 libmpv

Windows 常用命令：

```powershell
# 下载并校验 pin 的 libmpv 依赖
.\scripts\bootstrap.ps1

# 构建 Rust release、运行 workspace 测试并生成便携 ZIP
.\scripts\build.ps1 -BuildDir build-framegrab

# 仅运行 Rust 测试
rustup run stable-x86_64-pc-windows-gnu cargo test --workspace --locked

# 构建旧 C++ 实现（仅回退/对照）
.\scripts\build-cpp.ps1 -BuildDir build-framegrab-cpp

# 构建两种 MSI，需要 tools\wix4 中可用的 WiX 4 运行时
.\scripts\package.ps1
```

Linux 常用命令：

```bash
# Ubuntu 26.10 包名：libmpv2 / libmpv-dev，实际 SONAME 为 libmpv.so.2
sudo apt update
sudo apt install -y \
  build-essential pkg-config cmake ninja-build git \
  libmpv2 libmpv-dev libxkbcommon-dev libwayland-dev wayland-protocols \
  libx11-dev libx11-xcb-dev libxcb1-dev libxcb-render0-dev \
  libxcb-shape0-dev libxcb-xfixes0-dev libegl1-mesa-dev libgl1-mesa-dev

cargo fmt --all -- --check
cargo clippy --workspace --all-targets -- -D warnings
cargo test --workspace --locked
cargo build --release -p framegrab-app
```

Linux 启动前必须确认 `XDG_SESSION_TYPE=wayland`，且 `ldconfig -p | grep libmpv` 能找到 `libmpv.so.2`、`libmpv.so.1` 或兼容 SONAME。使用 `LIBMPV_PATH` 时可覆盖动态库路径。

验证要求：

- 修改时间计算、时间格式解析、文件名或路径逻辑时，更新 `framegrab-core` 单元测试。
- 提交前至少运行 `cargo test --workspace --locked`，并运行 `cargo clippy --workspace --all-targets -- -D warnings`。
- 修改播放、seek、截图、字幕或资源文件时，尽可能使用真实视频做手工验证。
- 批量截图必须验证目标帧确实变化或稳定后才会写文件，不能退化为仅等待固定时间。
- 修改 HDR/Dolby Vision 处理时，必须分别验证 SDR 截图输出不会携带 HDR 色彩标签。
- 修改 Linux 预览、libmpv render API 或 GL 纹理时，必须在原生 Wayland 会话验证窗口创建、播放、缩放/最小化恢复、100%/150% 缩放和关闭退出。
- 修改 `vendor/winit` 或 `vendor/egui-winit` 的 Wayland 拖放配置时，必须确认进程只创建一个 `wl_data_device`、运行 winit 的 `dnd::tests`，并在原生 Wayland 从文件管理器连续拖放多个视频，覆盖空窗口、已有视频、中文和空格路径。
- 截图任务期间必须继续推进 render context update，且 UI 不得阻塞在普通 libmpv 属性读取上，否则 GPU 截图可能与 render 线程互相等待。
- 修改安装包时，验证当前用户 MSI 的安装、启动、卸载和升级路径。

已知构建环境问题：

- 当前 MinGW `windres` 在包含中文的源码路径下可能报 `Bad file descriptor`。`scripts/build.ps1` 会通过临时 ASCII 盘符映射规避，不要因此修改产品代码。
- 不要复用从其他绝对路径迁移过来的 `CMakeCache.txt`。
- Rust `target/` 不应提交，构建脚本默认使用 `build-framegrab/` 作为 `CARGO_TARGET_DIR`。

## 修改约束

- 保持原生桌面实现；不要引入 Electron、WebView 或浏览器运行时。
- 不要移除 libmpv 动态加载方案，也不要提交 `libmpv-2.dll`、导入库或下载压缩包。
- UI、日志、错误提示使用简体中文。
- 所有路径和用户可见文本必须正确支持 Unicode。
- 中文路径、空格路径和长路径必须继续可用。
- 批处理截图必须等待目标帧真正渲染完成后再截图，不能用简单 sleep 替代帧就绪判断。
- 不要静默改变截图尺寸、SDR 导出策略、默认字幕关闭行为或自动均分公式。
- 自动均分位置公式固定为 `duration × i / (N + 1)`，其中 `i = 1..N`。
- 用户时间点超过视频时长时应拒绝，不应静默截断。
- 文件名、重名处理、设置持久化和安装路径变化时，需要同步更新文档和测试。
- 不要在源码、脚本、测试或文档中写入真实凭据、token、密码或私有服务器信息。

## 平台边界

- `crates/framegrab-app/src/preview.rs` 是预览窗口的平台适配层。
- Windows 使用 Win32 子窗口、libmpv `wid` 和 D3D11。
- Linux 使用 libmpv OpenGL render API 渲染到 eframe glow FBO/纹理，不依赖 `wid`；原生 Wayland 是正式路径，XWayland 不作为最终预览方案。
- macOS 后续实现 NSView/libmpv 表面，并补充签名、公证和 Universal Binary 构建。
- 新增平台逻辑时优先放到平台模块，不要把平台 API 分散写入截图或时间逻辑。

## Linux 上游补丁跟踪

- 在 Linux 下修改代码、新增功能或升级 eframe / egui / winit 前，先检查上游是否已经原生支持并验证 Wayland 文件拖放，且不会同时创建两个冲突的 `wl_data_device`。
- 如果上游已经解决该问题，应主动提示用户是否移除 `vendor/winit` 和 `vendor/egui-winit` 的本地补丁。
- 如果上游尚未解决，保持静默，不要在每个普通任务中重复提醒。

## Logo 和资源

- Logo 源图是 `resources/logo-source.png`。
- 生成图标使用：

```powershell
.\scripts\make_icon.ps1
```

- `resources/icons/`、`resources/icons/FrameGrab.ico` 和 `resources/app.ico` 都由脚本生成，不要手工单独修改某一个尺寸。
- 调整 Logo 尺寸后，重新构建可执行文件并重建便携包/MSI，否则安装包中的产品图标会与源码不一致。

## 发布

- 当前版本号位于 `Cargo.toml`、`crates/framegrab-app/build.rs`、旧 C++ 资源和两个 WiX 定义文件中，发布前统一修改。
- 发布文件命名使用 `FrameGrab-<version>-...`。
- 发布产物包括：便携 ZIP、当前用户 MSI、所有用户 MSI。
- 发布后更新并校验 `release/SHA256SUMS.txt`。
- 不要提交 ZIP、MSI、DLL、PDB、构建目录或 WiX 中间文件。
- 除非用户明确要求，不要创建 Git tag、GitHub Release 或强制推送。

## 协作约定

- 默认使用简体中文回复和编写用户文档。
- 会话标题格式为 `MMDD-标题`，只在会话开始需要时修改。
- 修改前先检查 `git status`，不要覆盖或回滚用户已有改动。
- 做项目代码变更时，必须创建新的 Git 工作树并在独立分支上修改，不得直接修改 `main`。
- 代码变更分支按类型使用英文前缀：新功能使用 `feat/`，修复使用 `fix/`，其他类型沿用对应前缀（如 `refactor/`、`chore/`）。
- 文档等非代码变更可以不创建工作树，直接在主分支 `main` 中修改。
- 未经明确要求不要在 `main` 上执行破坏性重写、force push 或删除远端分支。
- Git 提交描述使用中文；`feat`、`fix`、`docs`、`chore` 等类型前缀保持英文，即采用 `<type>: 中文描述` 格式。
- 完成代码修改后，按用户要求提交并推送；提交信息应准确概括本次变更。
