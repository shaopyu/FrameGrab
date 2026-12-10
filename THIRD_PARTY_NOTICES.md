# 第三方组件说明

## libmpv 0.42.0

本应用动态链接官方 libmpv 0.42.0 x86_64 LGPL 构建中的 `libmpv-2.dll`。

- 项目主页：https://github.com/mpv-player/mpv
- 许可证：LGPL-3.0-or-later（以随包 `LICENSE.LGPL` 为准）
- 用户可以在不修改应用主体的情况下替换同 ABI 版本的 `libmpv-2.dll`。

## Rust 依赖

Rust 依赖由 `Cargo.lock` 固定。主要运行时依赖包括：

- eframe / egui / winit / glow：MIT 或 Apache-2.0
- rfd、directories、crossbeam-channel、image：MIT 或 Apache-2.0
- libloading：ISC
- windows crate：MIT 或 Apache-2.0

各依赖的完整许可证文本可在其 crates.io 发布包中查看。

本应用不包含 Electron、Chromium、Node.js 或 .NET UI 运行时。
