# FrameGrab winit 0.30.13 Wayland DnD backport

This directory contains the crates.io `winit` 0.30.13 source so FrameGrab can
receive local files on native Wayland without falling back to XWayland.

Upstream winit 0.30.13 does not implement `wl_data_device` file drag-and-drop.
The incoming `text/uri-list` receiver in
`src/platform_impl/linux/wayland/seat/dnd.rs` is adapted from PdfCraft's
Apache-2.0 licensed winit backport:

- Upstream source: https://github.com/storytold/pdfcraft/pull/3254
- Reviewed revision: `bbff3bf6a700603ec6f8e847cd40473585ff9597`
- Winit base: `e9809ef54b18499bb4f2cac945719ecc2a61061b` (`0.30.13`)

FrameGrab applies only the native Wayland file-receive changes and Chinese
diagnostic messages. The vendored crate does not add outbound drag support or
clipboard behavior. Remove this local copy after the workspace migrates to a
winit release that includes Wayland file drag-and-drop upstream.

License: Apache-2.0. See `LICENSE` in this directory.
