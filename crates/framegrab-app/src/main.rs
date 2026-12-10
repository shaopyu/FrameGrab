#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod capture;
mod preview;
mod settings_store;

use std::path::{Path, PathBuf};
use std::sync::Arc;

use app::FrameGrabApp;

fn main() -> eframe::Result<()> {
    let initial_file = std::env::args_os().nth(1).map(PathBuf::from);
    let mut viewport = eframe::egui::ViewportBuilder::default()
        .with_inner_size([1280.0, 820.0])
        .with_min_inner_size([900.0, 600.0])
        .with_title("帧取 FrameGrab")
        .with_app_id("framegrab");
    if let Some(icon) = load_window_icon() {
        viewport = viewport.with_icon(icon);
    }
    let options = eframe::NativeOptions {
        viewport,
        renderer: eframe::Renderer::Glow,
        ..Default::default()
    };

    eframe::run_native(
        "帧取 FrameGrab",
        options,
        Box::new(move |cc| Ok(Box::new(FrameGrabApp::new(cc, initial_file)))),
    )
}

fn load_window_icon() -> Option<Arc<eframe::egui::IconData>> {
    let exe_dir = std::env::current_exe().ok()?.parent()?.to_path_buf();
    let candidates = [
        exe_dir.join("FrameGrab-256.png"),
        exe_dir.join("resources/icons/FrameGrab-256.png"),
        Path::new("resources/icons/FrameGrab-256.png").to_path_buf(),
    ];
    let image = candidates
        .iter()
        .find_map(|path| image::open(path).ok())?
        .into_rgba8();
    let (width, height) = image.dimensions();
    Some(Arc::new(eframe::egui::IconData {
        rgba: image.into_raw(),
        width,
        height,
    }))
}
