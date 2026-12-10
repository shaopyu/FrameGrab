use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use crossbeam_channel::{Receiver, unbounded};
use eframe::egui::{
    self, Align, Color32, FontData, FontFamily, FontId, Layout, RichText, Sense, Vec2,
};
use framegrab_core::{
    BatchMode, ImageFormat, OutputMode, Settings, ThemeMode, calculate_auto_times,
    containing_directory, format_time, parse_time,
};
use framegrab_mpv::{Event, Mpv};

use crate::capture::{self, CaptureMessage, CaptureRequest, CaptureTask};
use crate::preview::PreviewSurface;
use crate::settings_store;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Tab {
    Single,
    Batch,
}

const NUMBER_INPUT_SIZE: Vec2 = Vec2::new(76.0, 28.0);
const INPUT_HEIGHT: f32 = 28.0;

#[derive(Debug, Clone)]
struct SubtitleTrack {
    id: i64,
    label: String,
}

struct PlayerEvents {
    receiver: Receiver<Event>,
    stop: Arc<AtomicBool>,
    join: Option<JoinHandle<()>>,
}

pub struct FrameGrabApp {
    settings: Settings,
    preview: Option<PreviewSurface>,
    player: Option<Arc<Mpv>>,
    player_events: Option<PlayerEvents>,
    current_file: Option<PathBuf>,
    current_video_stem: String,
    initial_file: Option<PathBuf>,

    duration: f64,
    current_time: f64,
    file_loaded: bool,
    is_paused: bool,
    is_muted: bool,
    timeline_dragging: bool,

    subtitle_tracks: Vec<SubtitleTrack>,
    subtitle_selection: usize,
    subtitle_retry_until: Option<Instant>,
    subtitle_retry_at: Instant,

    active_tab: Tab,
    custom_times: Vec<f64>,
    custom_selected: Option<usize>,
    time_input: String,
    count_input: u32,
    quality_input: u8,

    status: String,
    status_error: bool,
    capture: Option<CaptureTask>,
    capture_progress: Option<(usize, usize)>,
    preview_error: Option<String>,
    closing: bool,
    _last_frame: Instant,
}

impl FrameGrabApp {
    pub fn new(cc: &eframe::CreationContext<'_>, initial_file: Option<PathBuf>) -> Self {
        install_style(&cc.egui_ctx);
        install_fonts(&cc.egui_ctx);
        cc.egui_ctx.set_theme(egui::ThemePreference::System);

        let settings = settings_store::load();
        let preview_result = PreviewSurface::new(cc);
        let preview_error = preview_result.as_ref().err().cloned();
        let preview = preview_result.ok();
        let initial_status = preview_error
            .as_ref()
            .map(|error| format!("视频预览初始化失败：{error}"))
            .unwrap_or_else(|| "打开视频或拖放文件到窗口".to_owned());

        Self {
            count_input: settings.auto_count,
            quality_input: settings.quality,
            settings,
            preview,
            player: None,
            player_events: None,
            current_file: None,
            current_video_stem: String::new(),
            initial_file,
            duration: 0.0,
            current_time: 0.0,
            file_loaded: false,
            is_paused: true,
            is_muted: false,
            timeline_dragging: false,
            subtitle_tracks: Vec::new(),
            subtitle_selection: 0,
            subtitle_retry_until: None,
            subtitle_retry_at: Instant::now(),
            active_tab: Tab::Single,
            custom_times: Vec::new(),
            custom_selected: None,
            time_input: String::new(),
            status: initial_status,
            status_error: preview_error.is_some(),
            capture: None,
            capture_progress: None,
            preview_error,
            closing: false,
            _last_frame: Instant::now(),
        }
    }

    fn set_status(&mut self, text: impl Into<String>, error: bool) {
        self.status = text.into();
        self.status_error = error;
    }

    fn save_settings(&mut self) {
        self.settings.auto_count = self.count_input.clamp(1, 999);
        self.settings.quality = self.quality_input.clamp(1, 100);
        if let Err(error) = settings_store::save(&self.settings) {
            self.set_status(format!("保存设置失败：{error}"), true);
        }
    }

    fn open_video(&mut self, path: PathBuf, ctx: &egui::Context) {
        if path.as_os_str().is_empty() {
            return;
        }
        if !path.is_file() {
            self.set_status(format!("视频文件不存在：{}", path.display()), true);
            return;
        }

        self.stop_capture();
        self.shutdown_player();

        self.current_video_stem = path
            .file_stem()
            .or_else(|| path.file_name())
            .map(|value| value.to_string_lossy().into_owned())
            .unwrap_or_else(|| "video".to_owned());
        self.current_file = Some(path.clone());
        self.file_loaded = false;
        self.duration = 0.0;
        self.current_time = 0.0;
        self.subtitle_tracks.clear();
        self.subtitle_selection = 0;
        self.subtitle_retry_until = None;
        self.custom_times.clear();
        self.custom_selected = None;
        self.capture_progress = None;

        if !self.ensure_player(ctx) {
            return;
        }
        let Some(player) = self.player.as_ref() else {
            return;
        };
        player.set_property("pause", "yes");
        player.set_property("sid", "no");
        player.set_property("sub-visibility", "no");
        if let Err(error) = player.load_file(&path) {
            self.set_status(format!("打开视频失败：{error}"), true);
            return;
        }
        self.set_status("正在加载视频...", false);
    }

    fn ensure_player(&mut self, ctx: &egui::Context) -> bool {
        if self.player.is_some() {
            return true;
        }
        let Some(preview) = self.preview.as_ref() else {
            self.set_status("当前平台尚不支持预览窗口嵌入", true);
            return false;
        };

        let player = match preview.create_player(ctx) {
            Ok(player) => Arc::new(player),
            Err(error) => {
                self.set_status(format!("libmpv 初始化失败：{error}"), true);
                return false;
            }
        };

        let (sender, receiver) = unbounded();
        let stop = Arc::new(AtomicBool::new(false));
        let worker_stop = Arc::clone(&stop);
        let worker_player = Arc::clone(&player);
        let repaint_ctx = ctx.clone();
        let join = thread::Builder::new()
            .name("framegrab-mpv-events".to_owned())
            .spawn(move || {
                while !worker_stop.load(Ordering::Acquire) {
                    let event = worker_player.wait_event(0.2);
                    let significant = matches!(
                        event,
                        Event::FileLoaded | Event::EndFileError(_) | Event::Shutdown
                    );
                    match event {
                        Event::None => {}
                        other => {
                            if sender.send(other).is_err() {
                                break;
                            }
                        }
                    }
                    if significant {
                        repaint_ctx.request_repaint();
                    }
                }
            });

        let Ok(join) = join else {
            self.set_status("无法启动 libmpv 事件线程", true);
            return false;
        };

        self.player = Some(player);
        self.player_events = Some(PlayerEvents {
            receiver,
            stop,
            join: Some(join),
        });
        true
    }

    fn shutdown_player(&mut self) {
        if let Some(events) = self.player_events.as_mut() {
            events.stop.store(true, Ordering::Release);
            if let Some(player) = self.player.as_ref() {
                player.wakeup();
            }
            if let Some(join) = events.join.take() {
                let _ = join.join();
            }
        }
        self.player_events = None;
        self.player = None;
        self.file_loaded = false;
    }

    fn poll_events(&mut self) {
        let events: Vec<Event> = self
            .player_events
            .as_ref()
            .map(|events| events.receiver.try_iter().collect())
            .unwrap_or_default();

        for event in events {
            match event {
                Event::FileLoaded => {
                    self.file_loaded = true;
                    self.duration = self
                        .player
                        .as_ref()
                        .and_then(|player| player.get_property_double("duration"))
                        .unwrap_or(0.0);
                    if let Some(player) = self.player.as_ref() {
                        player.set_property("pause", "yes");
                        player.set_property("sid", "no");
                        player.set_property("sub-visibility", "no");
                    }
                    self.subtitle_retry_until = Some(Instant::now() + Duration::from_secs(3));
                    self.subtitle_retry_at = Instant::now();
                    self.refresh_subtitles();
                    self.set_status(
                        format!(
                            "已加载：{}{}",
                            self.current_video_stem,
                            if self.duration > 0.0 {
                                format!(" · {}", format_time(self.duration, false))
                            } else {
                                String::new()
                            }
                        ),
                        false,
                    );
                }
                Event::EndFileError(error) => {
                    self.file_loaded = false;
                    self.set_status(format!("播放错误：{error}"), true);
                }
                Event::Shutdown => {
                    self.set_status("libmpv 已关闭", true);
                }
                Event::None => {}
            }
        }

        if self.capture.is_none() && self.file_loaded && self.subtitle_tracks.is_empty() {
            if let Some(until) = self.subtitle_retry_until {
                if Instant::now() < until && Instant::now() >= self.subtitle_retry_at {
                    self.subtitle_retry_at = Instant::now() + Duration::from_millis(250);
                    self.refresh_subtitles();
                }
            }
        }
    }

    fn refresh_subtitles(&mut self) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        let count = player.get_property_i64("track-list/count").unwrap_or(0);
        let mut tracks = Vec::new();
        for index in 0..count {
            let prefix = format!("track-list/{index}");
            if player
                .get_property_string(&format!("{prefix}/type"))
                .as_deref()
                != Some("sub")
            {
                continue;
            }
            let id = player
                .get_property_i64(&format!("{prefix}/id"))
                .unwrap_or(index + 1);
            let language = player
                .get_property_string(&format!("{prefix}/lang"))
                .unwrap_or_default();
            let title = player
                .get_property_string(&format!("{prefix}/title"))
                .unwrap_or_default();
            let codec = player
                .get_property_string(&format!("{prefix}/codec"))
                .unwrap_or_default();
            let image = player
                .get_property_flag(&format!("{prefix}/image"))
                .unwrap_or(false);

            let mut parts = Vec::new();
            if !language.is_empty() {
                parts.push(language);
            }
            if !title.is_empty() {
                parts.push(title);
            }
            if !codec.is_empty() {
                parts.push(codec);
            }
            if image {
                parts.push("位图".to_owned());
            }
            let label = if parts.is_empty() {
                format!("字幕 #{id}")
            } else {
                parts.join(" | ")
            };
            tracks.push(SubtitleTrack { id, label });
        }
        self.subtitle_tracks = tracks;
    }

    fn apply_subtitle_selection(&mut self) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        if self.subtitle_selection == 0 {
            player.set_property("sid", "no");
            player.set_property("sub-visibility", "no");
            return;
        }
        let Some(track) = self
            .subtitle_tracks
            .get(self.subtitle_selection.saturating_sub(1))
        else {
            return;
        };
        player.set_property("sid", &track.id.to_string());
        player.set_property("sub-visibility", "yes");
    }

    fn toggle_play_pause(&mut self) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        let paused = player.get_property_flag("pause").unwrap_or(true);
        player.set_property("pause", if paused { "no" } else { "yes" });
        self.is_paused = !paused;
    }

    fn nudge(&mut self, delta: f64) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        let position = player
            .get_property_double("time-pos")
            .unwrap_or(self.current_time);
        let target = (position + delta).clamp(0.0, self.duration.max(0.0));
        let target_text = format!("{target:.3}");
        let _ = player.command(&["seek", &target_text, "absolute+exact"]);
        self.current_time = target;
    }

    fn toggle_mute(&mut self) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        let muted = player.get_property_flag("mute").unwrap_or(false);
        player.set_property("mute", if muted { "no" } else { "yes" });
        self.is_muted = !muted;
    }

    fn seek_to(&self, seconds: f64) {
        let Some(player) = self.player.as_ref() else {
            return;
        };
        let target = seconds.clamp(0.0, self.duration.max(0.0));
        let target_text = format!("{target:.3}");
        let _ = player.command(&["seek", &target_text, "absolute+exact"]);
    }

    fn playback_snapshot(&mut self) {
        if !self.file_loaded || self.capture.is_some() || self.closing {
            return;
        }
        let Some(player) = self.player.as_ref() else {
            return;
        };
        if !self.timeline_dragging {
            if let Some(position) = player.get_property_double("time-pos") {
                self.current_time = position;
            }
        }
        if let Some(duration) = player.get_property_double("duration") {
            if duration.is_finite() && duration > 0.0 {
                self.duration = duration;
            }
        }
        self.is_paused = player.get_property_flag("pause").unwrap_or(true);
        self.is_muted = player.get_property_flag("mute").unwrap_or(false);
    }

    fn output_folder(&self) -> Option<PathBuf> {
        match self.settings.output_mode {
            OutputMode::CustomDirectory => Some(self.settings.output_folder.clone()),
            OutputMode::SourceDirectory => self
                .current_file
                .as_deref()
                .map(containing_directory)
                .filter(|path| !path.as_os_str().is_empty()),
        }
    }

    fn selected_subtitle_id(&self) -> Option<i64> {
        if self.subtitle_selection == 0 {
            None
        } else {
            self.subtitle_tracks
                .get(self.subtitle_selection - 1)
                .map(|track| track.id)
        }
    }

    fn start_capture(&mut self, mut times: Vec<f64>, mode: &str) {
        if self.capture.is_some() {
            return;
        }
        if !self.file_loaded {
            self.set_status("请先加载视频", true);
            return;
        }
        if times.is_empty() {
            self.set_status("没有可截取的时间点", true);
            return;
        }
        if let Some(seconds) = capture::times_over_duration(&times, self.duration) {
            self.set_status(
                format!("时间点超过视频时长：{}", format_time(seconds, true)),
                true,
            );
            return;
        }
        let Some(folder) = self.output_folder() else {
            self.set_status("无法确定输出目录", true);
            return;
        };
        let Some(player) = self.player.as_ref().cloned() else {
            self.set_status("播放器尚未初始化", true);
            return;
        };

        times.sort_by(|left, right| left.total_cmp(right));
        times.dedup_by(|left, right| (*left - *right).abs() < 0.001);
        let request = CaptureRequest {
            player,
            times,
            output_folder: folder,
            video_stem: self.current_video_stem.clone(),
            mode: mode.to_owned(),
            format: self.settings.image_format,
            quality: self.settings.quality,
            subtitle_id: self.selected_subtitle_id(),
        };
        match capture::start(request) {
            Ok(task) => {
                self.capture = Some(task);
                self.capture_progress = None;
                self.set_status("正在准备截图...", false);
            }
            Err(error) => self.set_status(error, true),
        }
    }

    fn poll_capture(&mut self) {
        let messages: Vec<CaptureMessage> = self
            .capture
            .as_ref()
            .map(|task| task.receiver.try_iter().collect())
            .unwrap_or_default();
        for message in messages {
            match message {
                CaptureMessage::Progress {
                    completed,
                    total,
                    seconds,
                } => {
                    self.capture_progress = Some((completed, total));
                    self.set_status(
                        format!(
                            "正在截图 {completed}/{total} · {}",
                            format_time(seconds, true)
                        ),
                        false,
                    );
                }
                CaptureMessage::Done { result, total } => {
                    if let Some(mut task) = self.capture.take() {
                        task.join();
                    }
                    match result {
                        Ok(completed) => {
                            self.capture_progress = Some((total, total));
                            self.set_status(format!("截图完成：已保存 {completed} 张"), false);
                        }
                        Err(error) => {
                            self.capture_progress = None;
                            self.set_status(error, true);
                        }
                    }
                }
            }
        }
    }

    fn cancel_capture(&mut self) {
        if let Some(task) = self.capture.as_ref() {
            task.cancel();
            self.set_status("正在取消截图任务...", false);
        }
    }

    fn stop_capture(&mut self) {
        if let Some(mut task) = self.capture.take() {
            task.cancel();
            task.join();
        }
        self.capture_progress = None;
    }

    fn add_custom_time(&mut self) {
        let Some(seconds) = parse_time(&self.time_input) else {
            self.set_status("时间格式无效，例如 00:25:00.000", true);
            return;
        };
        if self.duration > 0.0 && seconds > self.duration {
            self.set_status(
                format!("时间点超过视频时长：{}", format_time(seconds, true)),
                true,
            );
            return;
        }
        self.custom_times.push(seconds);
        self.custom_selected = Some(self.custom_times.len() - 1);
        self.time_input.clear();
        self.set_status(
            format!("已添加时间点：{}", format_time(seconds, true)),
            false,
        );
    }

    fn add_current_time(&mut self) {
        if !self.file_loaded {
            self.set_status("请先加载视频", true);
            return;
        }
        self.custom_times.push(self.current_time);
        self.custom_selected = Some(self.custom_times.len() - 1);
        self.set_status(
            format!("已添加当前位置：{}", format_time(self.current_time, true)),
            false,
        );
    }

    fn preview_custom_time(&mut self) {
        let Some(index) = self.custom_selected else {
            self.set_status("请先选择时间点", true);
            return;
        };
        let Some(seconds) = self.custom_times.get(index).copied() else {
            return;
        };
        self.seek_to(seconds);
        self.set_status(format!("预览：{}", format_time(seconds, true)), false);
    }

    fn delete_custom_time(&mut self) {
        let Some(index) = self.custom_selected else {
            self.set_status("请先选择时间点", true);
            return;
        };
        if index < self.custom_times.len() {
            self.custom_times.remove(index);
            self.custom_selected = if self.custom_times.is_empty() {
                None
            } else {
                Some(index.min(self.custom_times.len() - 1))
            };
        }
    }

    fn choose_output_folder(&mut self) {
        if let Some(folder) = rfd::FileDialog::new()
            .set_directory(&self.settings.output_folder)
            .pick_folder()
        {
            self.settings.output_folder = folder;
            self.save_settings();
        }
    }

    fn choose_video(&mut self, ctx: &egui::Context) {
        if let Some(path) = rfd::FileDialog::new()
            .add_filter(
                "视频文件",
                &[
                    "mp4", "mkv", "mov", "m4v", "ts", "m2ts", "mts", "webm", "avi", "wmv", "flv",
                    "mpg", "mpeg",
                ],
            )
            .add_filter("所有文件", &["*"])
            .pick_file()
        {
            self.open_video(path, ctx);
        }
    }

    fn handle_dropped_files(&mut self, ctx: &egui::Context) {
        let dropped = ctx.input(|input| {
            input
                .raw
                .dropped_files
                .iter()
                .filter_map(|file| file.path.clone())
                .find(|path| path.is_file())
        });
        if let Some(path) = dropped {
            if self.capture.is_some() {
                self.set_status("截图任务进行中，完成或取消后再打开其他视频", true);
                return;
            }
            self.open_video(path, ctx);
        }
    }

    fn apply_theme(&self, ctx: &egui::Context) {
        let preference = match self.settings.theme {
            ThemeMode::System => egui::ThemePreference::System,
            ThemeMode::Dark => egui::ThemePreference::Dark,
            ThemeMode::Light => egui::ThemePreference::Light,
        };
        ctx.set_theme(preference);
    }

    fn toolbar(&mut self, ctx: &egui::Context) {
        let dark = ctx.theme() == egui::Theme::Dark;
        let panel = if dark {
            Color32::from_rgb(22, 26, 34)
        } else {
            Color32::from_rgb(246, 248, 252)
        };
        egui::TopBottomPanel::top("toolbar")
            .frame(
                egui::Frame::new()
                    .fill(panel)
                    .inner_margin(egui::Margin::symmetric(18, 12)),
            )
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    ui.label(RichText::new("帧取").size(22.0).strong());
                    ui.label(
                        RichText::new("FrameGrab")
                            .size(15.0)
                            .color(Color32::from_rgb(76, 132, 255)),
                    );
                    if let Some(path) = self.current_file.as_ref() {
                        ui.separator();
                        ui.label(
                            RichText::new(path.file_name().unwrap_or_default().to_string_lossy())
                                .color(ui.visuals().weak_text_color()),
                        );
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        if ui
                            .add_enabled(
                                self.capture.is_none() && !self.closing,
                                egui::Button::new("打开视频").min_size(Vec2::new(112.0, 32.0)),
                            )
                            .clicked()
                        {
                            self.choose_video(ctx);
                        }
                        let old_theme = self.settings.theme;
                        egui::ComboBox::from_id_salt("theme")
                            .width(110.0)
                            .selected_text(theme_name(self.settings.theme))
                            .show_ui(ui, |ui| {
                                ui.selectable_value(
                                    &mut self.settings.theme,
                                    ThemeMode::System,
                                    "跟随系统",
                                );
                                ui.selectable_value(
                                    &mut self.settings.theme,
                                    ThemeMode::Dark,
                                    "深色",
                                );
                                ui.selectable_value(
                                    &mut self.settings.theme,
                                    ThemeMode::Light,
                                    "浅色",
                                );
                            });
                        ui.label("主题");
                        if old_theme != self.settings.theme {
                            self.save_settings();
                        }
                    });
                });
            });
    }

    fn preview_panel(&mut self, ctx: &egui::Context, frame: &mut eframe::Frame) {
        let dark = ctx.theme() == egui::Theme::Dark;
        let background = if dark {
            Color32::from_rgb(13, 16, 22)
        } else {
            Color32::from_rgb(226, 232, 241)
        };
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(background).inner_margin(18.0))
            .show(ctx, |ui| {
                let transport_height = 105.0;
                let preview_size = Vec2::new(
                    ui.available_width(),
                    (ui.available_height() - transport_height).max(180.0),
                );
                let (rect, _) = ui.allocate_exact_size(preview_size, Sense::hover());
                let painter = ui.painter_at(rect);
                painter.rect_filled(rect, 10.0, Color32::BLACK);
                painter.text(
                    rect.center(),
                    egui::Align2::CENTER_CENTER,
                    if self.current_file.is_some() {
                        "视频预览"
                    } else {
                        "拖放视频文件到此处"
                    },
                    FontId::proportional(16.0),
                    Color32::from_rgb(115, 125, 145),
                );

                if let Some(preview) = self.preview.as_mut() {
                    preview.update(
                        (rect.min.x, rect.min.y, rect.width(), rect.height()),
                        ctx.pixels_per_point(),
                        self.file_loaded,
                    );
                }

                let paint_result = match self.preview.as_mut() {
                    Some(preview) => preview.paint(ui, rect, frame, self.player.as_deref()),
                    None => Ok(()),
                };
                if let Err(error) = paint_result {
                    if self.preview_error.as_deref() != Some(error.as_str()) {
                        self.preview_error = Some(error.clone());
                        self.set_status(format!("视频预览失败：{error}"), true);
                    }
                }

                ui.add_space(10.0);
                self.transport_controls(ui);
            });
    }

    fn transport_controls(&mut self, ui: &mut egui::Ui) {
        let enabled = self.file_loaded && self.capture.is_none() && !self.closing;
        ui.horizontal(|ui| {
            if ui
                .add_enabled(
                    enabled,
                    egui::Button::new("-5 秒").min_size(Vec2::new(72.0, 32.0)),
                )
                .clicked()
            {
                self.nudge(-5.0);
            }
            if ui
                .add_enabled(
                    enabled,
                    egui::Button::new(if self.is_paused { "播放" } else { "暂停" })
                        .min_size(Vec2::new(82.0, 32.0)),
                )
                .clicked()
            {
                self.toggle_play_pause();
            }
            if ui
                .add_enabled(
                    enabled,
                    egui::Button::new("+5 秒").min_size(Vec2::new(72.0, 32.0)),
                )
                .clicked()
            {
                self.nudge(5.0);
            }
            if ui
                .add_enabled(
                    enabled,
                    egui::Button::new(if self.is_muted {
                        "取消静音"
                    } else {
                        "静音"
                    })
                    .min_size(Vec2::new(72.0, 32.0)),
                )
                .clicked()
            {
                self.toggle_mute();
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                ui.label(
                    RichText::new(format!(
                        "{} / {}",
                        format_time(self.current_time, false),
                        format_time(self.duration, false)
                    ))
                    .monospace(),
                );
            });
        });

        ui.add_space(8.0);
        let mut value = self.current_time;
        let response = ui.add_enabled(
            enabled,
            egui::Slider::new(&mut value, 0.0..=self.duration.max(0.001))
                .show_value(false)
                .trailing_fill(true),
        );
        self.timeline_dragging = response.dragged();
        if response.changed() {
            self.current_time = value;
            self.seek_to(value);
        }
    }

    fn settings_panel(&mut self, ctx: &egui::Context) {
        let dark = ctx.theme() == egui::Theme::Dark;
        let panel_color = if dark {
            Color32::from_rgb(22, 26, 34)
        } else {
            Color32::from_rgb(248, 250, 253)
        };
        egui::SidePanel::right("settings")
            .resizable(false)
            .exact_width(370.0)
            .frame(
                egui::Frame::new()
                    .fill(panel_color)
                    .inner_margin(egui::Margin::symmetric(18, 16)),
            )
            .show(ctx, |ui| {
                egui::ScrollArea::vertical().show(ui, |ui| {
                    ui.label(RichText::new("内嵌字幕").strong());
                    let subtitle_text = if self.subtitle_selection == 0 {
                        "关闭".to_owned()
                    } else {
                        self.subtitle_tracks
                            .get(self.subtitle_selection - 1)
                            .map(|track| track.label.clone())
                            .unwrap_or_else(|| "关闭".to_owned())
                    };
                    let old_subtitle = self.subtitle_selection;
                    ui.add_enabled_ui(self.capture.is_none(), |ui| {
                        egui::ComboBox::from_id_salt("subtitle")
                            .width(ui.available_width())
                            .selected_text(subtitle_text)
                            .show_ui(ui, |ui| {
                                ui.selectable_value(&mut self.subtitle_selection, 0, "关闭");
                                for (index, track) in self.subtitle_tracks.iter().enumerate() {
                                    ui.selectable_value(
                                        &mut self.subtitle_selection,
                                        index + 1,
                                        &track.label,
                                    );
                                }
                            });
                    });
                    if old_subtitle != self.subtitle_selection {
                        self.apply_subtitle_selection();
                        let label = if self.subtitle_selection == 0 {
                            "关闭".to_owned()
                        } else {
                            self.subtitle_tracks
                                .get(self.subtitle_selection - 1)
                                .map(|track| track.label.clone())
                                .unwrap_or_else(|| "关闭".to_owned())
                        };
                        self.set_status(format!("内嵌字幕：{label}"), false);
                    }

                    ui.add_space(14.0);
                    ui.label(RichText::new("输出目录").strong());
                    let old_mode = self.settings.output_mode;
                    egui::ComboBox::from_id_salt("output-mode")
                        .width(ui.available_width())
                        .selected_text(match self.settings.output_mode {
                            OutputMode::CustomDirectory => "指定文件夹",
                            OutputMode::SourceDirectory => "源视频目录",
                        })
                        .show_ui(ui, |ui| {
                            ui.selectable_value(
                                &mut self.settings.output_mode,
                                OutputMode::CustomDirectory,
                                "指定文件夹",
                            );
                            ui.selectable_value(
                                &mut self.settings.output_mode,
                                OutputMode::SourceDirectory,
                                "源视频目录",
                            );
                        });
                    if old_mode != self.settings.output_mode {
                        self.save_settings();
                    }

                    if self.settings.output_mode == OutputMode::CustomDirectory {
                        ui.horizontal(|ui| {
                            let text = self.settings.output_folder.to_string_lossy().into_owned();
                            let width = (ui.available_width() - 82.0).max(80.0);
                            ui.add_sized(
                                [width, INPUT_HEIGHT],
                                centered_singleline(&mut text.clone()).interactive(false),
                            );
                            if ui
                                .add_sized([74.0, 28.0], egui::Button::new("浏览"))
                                .clicked()
                            {
                                self.choose_output_folder();
                            }
                        });
                    }

                    ui.add_space(14.0);
                    ui.horizontal(|ui| {
                        ui.label(RichText::new("格式").strong());
                        let old_format = self.settings.image_format;
                        egui::ComboBox::from_id_salt("format")
                            .width(100.0)
                            .selected_text(self.settings.image_format.display_name())
                            .show_ui(ui, |ui| {
                                for format in ImageFormat::ALL {
                                    ui.selectable_value(
                                        &mut self.settings.image_format,
                                        format,
                                        format.display_name(),
                                    );
                                }
                            });
                        if old_format != self.settings.image_format {
                            self.save_settings();
                        }
                        ui.add_space(16.0);
                        ui.label("质量");
                        let old_quality = self.quality_input;
                        ui.add_sized(
                            NUMBER_INPUT_SIZE,
                            egui::DragValue::new(&mut self.quality_input)
                                .range(1..=100)
                                .speed(0.5),
                        );
                        if old_quality != self.quality_input {
                            self.save_settings();
                        }
                    });

                    ui.add_space(16.0);
                    ui.horizontal(|ui| {
                        if ui
                            .selectable_label(self.active_tab == Tab::Single, "单张截图")
                            .clicked()
                        {
                            self.active_tab = Tab::Single;
                        }
                        if ui
                            .selectable_label(self.active_tab == Tab::Batch, "批量截图")
                            .clicked()
                        {
                            self.active_tab = Tab::Batch;
                        }
                    });
                    ui.separator();

                    match self.active_tab {
                        Tab::Single => self.single_capture_ui(ui),
                        Tab::Batch => self.batch_capture_ui(ui),
                    }

                    ui.add_space(10.0);
                    ui.separator();
                    ui.label(RichText::new(&self.status).color(if self.status_error {
                        Color32::from_rgb(236, 96, 96)
                    } else {
                        ui.visuals().weak_text_color()
                    }));
                    if let Some((completed, total)) = self.capture_progress {
                        ui.add(
                            egui::ProgressBar::new(completed as f32 / total.max(1) as f32)
                                .show_percentage(),
                        );
                    }
                    if self.capture.is_some() && ui.button("取消截图").clicked() {
                        self.cancel_capture();
                    }
                });
            });
    }

    fn single_capture_ui(&mut self, ui: &mut egui::Ui) {
        ui.add_space(10.0);
        ui.label(
            RichText::new(format!(
                "当前时间：{}",
                format_time(self.current_time, true)
            ))
            .monospace(),
        );
        if ui
            .add_enabled(
                self.file_loaded && self.capture.is_none(),
                egui::Button::new("截取当前帧").min_size(Vec2::new(ui.available_width(), 40.0)),
            )
            .clicked()
        {
            self.start_capture(vec![self.current_time], "single");
        }
    }

    fn batch_capture_ui(&mut self, ui: &mut egui::Ui) {
        ui.add_space(10.0);
        let old_mode = self.settings.batch_mode;
        ui.radio_value(
            &mut self.settings.batch_mode,
            BatchMode::Auto,
            "按数量自动均分",
        );
        ui.radio_value(
            &mut self.settings.batch_mode,
            BatchMode::Custom,
            "自定义时间点",
        );
        if old_mode != self.settings.batch_mode {
            self.save_settings();
        }

        ui.add_space(10.0);
        if self.settings.batch_mode == BatchMode::Auto {
            ui.horizontal(|ui| {
                ui.label("截图数量");
                let old_count = self.count_input;
                ui.add_sized(
                    NUMBER_INPUT_SIZE,
                    egui::DragValue::new(&mut self.count_input)
                        .range(1..=999)
                        .speed(1.0),
                );
                if old_count != self.count_input {
                    self.save_settings();
                }
            });
        } else {
            ui.horizontal(|ui| {
                let width = (ui.available_width() - 82.0).max(100.0);
                ui.add_sized(
                    [width, INPUT_HEIGHT],
                    centered_singleline(&mut self.time_input).hint_text("例如 00:25:00.000"),
                );
                if ui
                    .add_sized([74.0, 28.0], egui::Button::new("添加"))
                    .clicked()
                {
                    self.add_custom_time();
                }
            });
            ui.horizontal(|ui| {
                if ui.button("添加当前位置").clicked() {
                    self.add_current_time();
                }
                if ui
                    .add_enabled(self.capture.is_none(), egui::Button::new("预览"))
                    .clicked()
                {
                    self.preview_custom_time();
                }
                if ui.button("删除").clicked() {
                    self.delete_custom_time();
                }
            });
            egui::Frame::new()
                .fill(ui.visuals().extreme_bg_color)
                .inner_margin(6.0)
                .show(ui, |ui| {
                    egui::ScrollArea::vertical()
                        .max_height(130.0)
                        .show(ui, |ui| {
                            if self.custom_times.is_empty() {
                                ui.label(
                                    RichText::new("尚未添加时间点")
                                        .color(ui.visuals().weak_text_color()),
                                );
                            }
                            for index in 0..self.custom_times.len() {
                                let selected = self.custom_selected == Some(index);
                                let text = format!(
                                    "{}. {}",
                                    index + 1,
                                    format_time(self.custom_times[index], true)
                                );
                                if ui.selectable_label(selected, text).clicked() {
                                    self.custom_selected = Some(index);
                                }
                            }
                        });
                });
        }

        ui.add_space(10.0);
        if ui
            .add_enabled(
                self.file_loaded && self.capture.is_none(),
                egui::Button::new("开始批量截图").min_size(Vec2::new(ui.available_width(), 40.0)),
            )
            .clicked()
        {
            let (times, mode) = match self.settings.batch_mode {
                BatchMode::Auto => (
                    calculate_auto_times(self.duration, self.count_input),
                    "auto",
                ),
                BatchMode::Custom => (self.custom_times.clone(), "custom"),
            };
            self.start_capture(times, mode);
        }
    }
}

impl eframe::App for FrameGrabApp {
    fn update(&mut self, ctx: &egui::Context, frame: &mut eframe::Frame) {
        self.apply_theme(ctx);
        self.handle_dropped_files(ctx);
        self.poll_events();
        self.poll_capture();
        self.playback_snapshot();

        if self.initial_file.is_some() {
            let path = self.initial_file.take().expect("initial file checked");
            self.open_video(path, ctx);
        }

        if ctx.input(|input| input.viewport().close_requested()) {
            if self.capture.is_some() {
                if let Some(task) = self.capture.as_ref() {
                    task.cancel();
                }
                self.closing = true;
                self.set_status("正在取消截图并退出...", false);
                ctx.send_viewport_cmd(egui::ViewportCommand::CancelClose);
            } else {
                self.shutdown_player();
                self.save_settings();
            }
        }

        if self.closing && self.capture.is_none() {
            self.shutdown_player();
            self.save_settings();
            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
        }

        self.toolbar(ctx);
        self.settings_panel(ctx);
        self.preview_panel(ctx, frame);

        if self.file_loaded || self.capture.is_some() || self.closing {
            ctx.request_repaint_after(Duration::from_millis(80));
        }
        self._last_frame = Instant::now();
    }

    fn on_exit(&mut self, gl: Option<&glow::Context>) {
        self.stop_capture();
        self.shutdown_player();
        self.save_settings();
        if let Some(preview) = self.preview.as_mut() {
            preview.destroy(gl);
        }
    }
}

impl Drop for FrameGrabApp {
    fn drop(&mut self) {
        self.stop_capture();
        self.shutdown_player();
        self.save_settings();
    }
}

fn centered_singleline(text: &mut String) -> egui::TextEdit<'_> {
    egui::TextEdit::singleline(text).vertical_align(Align::Center)
}

fn install_style(ctx: &egui::Context) {
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = Vec2::new(8.0, 8.0);
        style.spacing.button_padding = Vec2::new(12.0, 6.0);
        style.visuals.selection.bg_fill = Color32::from_rgb(75, 132, 255);
        style.visuals.hyperlink_color = Color32::from_rgb(75, 132, 255);
        for widget in [
            &mut style.visuals.widgets.inactive,
            &mut style.visuals.widgets.hovered,
            &mut style.visuals.widgets.active,
            &mut style.visuals.widgets.noninteractive,
            &mut style.visuals.widgets.open,
        ] {
            widget.corner_radius = egui::CornerRadius::same(6);
        }
        if style.visuals.dark_mode {
            style.visuals.widgets.inactive.weak_bg_fill = Color32::from_rgb(38, 45, 58);
            style.visuals.widgets.inactive.bg_stroke =
                egui::Stroke::new(1.0_f32, Color32::from_rgb(62, 72, 90));
            style.visuals.widgets.hovered.weak_bg_fill = Color32::from_rgb(47, 58, 76);
            style.visuals.widgets.hovered.bg_stroke =
                egui::Stroke::new(1.0_f32, Color32::from_rgb(91, 131, 205));
        } else {
            style.visuals.widgets.inactive.weak_bg_fill = Color32::from_rgb(239, 243, 249);
            style.visuals.widgets.inactive.bg_stroke =
                egui::Stroke::new(1.0_f32, Color32::from_rgb(203, 212, 225));
            style.visuals.widgets.hovered.weak_bg_fill = Color32::from_rgb(230, 239, 255);
            style.visuals.widgets.hovered.bg_stroke =
                egui::Stroke::new(1.0_f32, Color32::from_rgb(111, 157, 235));
            style.visuals.widgets.inactive.fg_stroke =
                egui::Stroke::new(1.0_f32, Color32::from_rgb(38, 48, 66));
        }
    });
}
fn install_fonts(ctx: &egui::Context) {
    let mut fonts = egui::FontDefinitions::default();

    for (index, path) in cjk_font_candidates().iter().enumerate() {
        if let Ok(bytes) = std::fs::read(path) {
            let name = format!("cjk-{index}");
            fonts
                .font_data
                .insert(name.clone(), Arc::new(FontData::from_owned(bytes)));
            for family in [FontFamily::Proportional, FontFamily::Monospace] {
                fonts.families.entry(family).or_default().push(name.clone());
            }
            break;
        }
    }
    ctx.set_fonts(fonts);
}

fn cjk_font_candidates() -> Vec<PathBuf> {
    #[cfg(target_os = "windows")]
    {
        let fonts = std::env::var_os("WINDIR")
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from(r"C:\Windows"))
            .join("Fonts");
        return ["simhei.ttf", "msyh.ttc", "Deng.ttf", "simsun.ttc"]
            .into_iter()
            .map(|name| fonts.join(name))
            .collect();
    }
    #[cfg(target_os = "linux")]
    {
        return [
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        ]
        .into_iter()
        .map(PathBuf::from)
        .collect();
    }
    #[cfg(target_os = "macos")]
    {
        return vec![
            PathBuf::from("/System/Library/Fonts/PingFang.ttc"),
            PathBuf::from("/System/Library/Fonts/STHeiti Light.ttc"),
        ];
    }
    #[allow(unreachable_code)]
    Vec::new()
}

fn theme_name(theme: ThemeMode) -> &'static str {
    match theme {
        ThemeMode::System => "跟随系统",
        ThemeMode::Dark => "深色",
        ThemeMode::Light => "浅色",
    }
}

#[cfg(test)]
mod ui_tests {
    use super::*;

    #[test]
    fn numeric_input_keeps_fixed_size_in_button_and_edit_modes() {
        let context = egui::Context::default();
        install_style(&context);
        let mut value = 4_u32;
        let mut first_id = None;
        let mut inner_widths = Vec::new();

        for frame in 0..2 {
            let mut width = None;
            let _ = context.run(egui::RawInput::default(), |ctx| {
                egui::CentralPanel::default().show(ctx, |ui| {
                    ui.horizontal(|ui| {
                        let response = ui.add_sized(
                            NUMBER_INPUT_SIZE,
                            egui::DragValue::new(&mut value).range(1..=999),
                        );
                        width = Some(response.rect.width());
                        first_id.get_or_insert(response.id);
                    });
                });
            });
            inner_widths.push(width.expect("数值输入框应完成布局"));
            if frame == 0 {
                context.memory_mut(|memory| memory.request_focus(first_id.expect("已有控件 ID")));
            }
        }

        let edit_margin = 2.0 * context.style().spacing.button_padding.x;
        let visual_widths = [inner_widths[0], inner_widths[1] + edit_margin];
        assert_eq!(visual_widths[0], NUMBER_INPUT_SIZE.x);
        assert_eq!(visual_widths[1], NUMBER_INPUT_SIZE.x);
        assert!(context.memory(|memory| memory.has_focus(first_id.expect("已有控件 ID"))));
    }

    #[test]
    fn singleline_text_is_vertically_centered() {
        let context = egui::Context::default();
        let mut text = String::new();
        let mut vertical_delta = None;

        let _ = context.run(egui::RawInput::default(), |ctx| {
            egui::CentralPanel::default().show(ctx, |ui| {
                let output = centered_singleline(&mut text)
                    .min_size(Vec2::new(180.0, INPUT_HEIGHT))
                    .show(ui);
                let text_center = output.galley_pos.y + output.galley.size().y / 2.0;
                vertical_delta = Some((text_center - output.response.rect.center().y).abs());
            });
        });

        assert!(vertical_delta.expect("文本输入框应完成布局") < 0.5);
    }
}
