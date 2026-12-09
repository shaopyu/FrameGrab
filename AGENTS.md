# AGENTS.md

本文件适用于仓库根目录及其所有子目录。开始修改前先阅读本文件；若子目录中存在更具体的 `AGENTS.md`，以更具体的文件为准。

## 项目定位

FrameGrab 是 Windows 10/11 x64 原生视频自动截图工具。

- 使用 C++20、Win32、Direct2D/DirectWrite。
- 播放器和截图引擎是动态链接的 LGPL libmpv 0.42。
- 不使用 Electron、Chromium、Node.js UI、WebView 或 .NET UI。
- 优先保证体积小、启动快、交互响应快。
- HDR/Dolby Vision 在支持的显示器上直通预览；截图统一输出兼容性优先的 8-bit sRGB SDR 图片。
- 支持嵌入字幕轨选择、单张截图、按数量自动均分截图和自定义时间点截图。

## 代码结构

- `src/`：应用入口、Win32 UI、libmpv 控制、截图任务和时间工具。
- `tests/`：不依赖播放器的核心逻辑测试。
- `resources/`：Windows 资源、Logo 源图和生成后的图标。
- `scripts/`：依赖下载、构建、图标生成和 MSI 打包脚本。
- `packaging/`：当前用户和所有用户两个 WiX 安装包定义。
- `third_party/`、`build-*/`、`tools/`、`release/portable/`、ZIP/MSI：本地生成或下载内容，不应提交。

## 构建与测试

环境要求：

- Windows 10/11 x64
- WinLibs MinGW-w64 UCRT/POSIX，包含 CMake 和 Ninja
- PowerShell 7

常用命令：

```powershell
# 下载并校验 pin 的 libmpv 依赖
.\scripts\bootstrap.ps1

# 完整构建、运行单元测试并生成便携 ZIP
.\scripts\build.ps1 -BuildDir build-framegrab

# 构建两种 MSI，需要 tools\wix4 中可用的 WiX 4 运行时
.\scripts\package.ps1
```

验证要求：

- 修改截图时间计算、时间格式解析、文件名或路径逻辑时，更新 `tests/core_tests.cpp`。
- 提交前至少运行 `core_tests.exe`。
- 修改播放、seek、截图、字幕或资源文件时，尽可能使用真实视频做手工验证。
- 修改 HDR/Dolby Vision 处理时，必须分别验证 SDR 截图输出不会携带 HDR 色彩标签。
- 修改安装包时，验证当前用户 MSI 的安装、启动、卸载和升级路径。

已知构建环境问题：

- 当前 MinGW `windres` 在包含中文的源码路径下可能报 `Bad file descriptor`。遇到此问题时，将源码复制到纯 ASCII 临时路径进行构建，再把生成物复制回项目；不要因此修改产品代码。
- 不要复用从其他绝对路径迁移过来的 `CMakeCache.txt`。路径变化后使用新的 `build-*` 目录重新配置。

## 修改约束

- 保持原生实现；不要引入 Electron、WebView 或依赖大型 UI 运行时。
- 不要移除 libmpv 动态链接方案，也不要提交 `libmpv-2.dll`、导入库或下载压缩包。
- UI、日志、错误提示使用简体中文。
- 所有路径和用户可见文本必须正确支持 Unicode。
- 中文路径、空格路径和长路径必须继续可用。
- 批处理截图必须等待目标帧真正渲染完成后再截图，不能用简单 sleep 替代帧就绪判断。
- 不要静默改变截图尺寸、SDR 导出策略、默认字幕关闭行为或自动均分公式。
- 自动均分位置公式固定为 `duration × i / (N + 1)`，其中 `i = 1..N`。
- 用户时间点超过视频时长时应拒绝，不应静默截断。
- 文件名、重名处理、设置持久化和安装路径变化时，需要同步更新文档和测试。
- 不要在源码、脚本、测试或文档中写入真实凭据、token、密码或私有服务器信息。

## Logo 和资源

- Logo 源图是 `resources/logo-source.png`。
- 生成图标使用：

```powershell
.\scripts\make_icon.ps1
```

- `resources/icons/`、`resources/icons/FrameGrab.ico` 和 `resources/app.ico` 都由脚本生成，不要手工单独修改某一个尺寸。
- 调整 Logo 尺寸后，重新构建可执行文件并重建便携包/MSI，否则安装包中的产品图标会与源码不一致。

## 发布

- 版本号目前位于 `CMakeLists.txt`、`resources/app.rc` 和两个 WiX 定义文件中，发布前统一修改。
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
