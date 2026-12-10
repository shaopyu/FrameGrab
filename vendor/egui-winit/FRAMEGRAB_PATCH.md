# FrameGrab egui-winit 0.31.1 clipboard patch

This directory contains the crates.io `egui-winit` 0.31.1 source.

On native Wayland, upstream `egui-winit` enables `smithay-clipboard`, which
creates a second `wl_data_device` after winit has created its own. GNOME sends
incoming drag-and-drop offers to the newer device, where `smithay-clipboard`
does not forward file drops. The result is a forbidden drag cursor even though
winit has a `wl_data_device` bound.

FrameGrab removes `smithay-clipboard` from the `clipboard` feature and keeps
the `arboard` system clipboard backend. This leaves winit's data device as the
recipient for native Wayland file drops.

License: MIT OR Apache-2.0. See `LICENSE-MIT` and `LICENSE-APACHE`.
