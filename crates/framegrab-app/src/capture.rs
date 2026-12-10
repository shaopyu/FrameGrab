use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use crossbeam_channel::{Receiver, Sender, unbounded};
use framegrab_core::{ImageFormat, ensure_directory, format_time, make_capture_path};
use framegrab_mpv::Mpv;

#[derive(Clone)]
pub struct CaptureRequest {
    pub player: Arc<Mpv>,
    pub times: Vec<f64>,
    pub output_folder: PathBuf,
    pub video_stem: String,
    pub mode: String,
    pub format: ImageFormat,
    pub quality: u8,
    pub subtitle_id: Option<i64>,
}

#[derive(Debug)]
pub enum CaptureMessage {
    Progress {
        completed: usize,
        total: usize,
        seconds: f64,
    },
    Done {
        result: Result<usize, String>,
        total: usize,
    },
}

pub struct CaptureTask {
    pub cancel: Arc<AtomicBool>,
    pub receiver: Receiver<CaptureMessage>,
    pub join: Option<JoinHandle<()>>,
}

impl CaptureTask {
    pub fn cancel(&self) {
        self.cancel.store(true, Ordering::Release);
    }

    pub fn join(&mut self) {
        if let Some(join) = self.join.take() {
            let _ = join.join();
        }
    }
}

pub fn start(request: CaptureRequest) -> Result<CaptureTask, String> {
    if request.times.is_empty() {
        return Err("没有可截取的时间点".to_owned());
    }
    ensure_directory(&request.output_folder)
        .map_err(|error| format!("无法创建输出文件夹：{error}"))?;

    let cancel = Arc::new(AtomicBool::new(false));
    let worker_cancel = Arc::clone(&cancel);
    let (sender, receiver) = unbounded();

    let join = thread::Builder::new()
        .name("framegrab-capture".to_owned())
        .spawn(move || run_capture(request, worker_cancel, sender))
        .map_err(|error| format!("无法启动截图线程：{error}"))?;

    Ok(CaptureTask {
        cancel,
        receiver,
        join: Some(join),
    })
}

fn run_capture(request: CaptureRequest, cancel: Arc<AtomicBool>, sender: Sender<CaptureMessage>) {
    let total = request.times.len();
    let original_muted = request.player.get_property_flag("mute").unwrap_or(false);
    request.player.set_property("mute", "yes");
    request.player.set_property("pause", "yes");

    let mut result = Ok(0);
    for (index, seconds) in request.times.iter().copied().enumerate() {
        if cancel.load(Ordering::Acquire) {
            result = Err("任务已取消".to_owned());
            break;
        }

        match capture_one(&request, seconds, index + 1, &cancel) {
            Ok(()) => {
                result = Ok(index + 1);
                let _ = sender.send(CaptureMessage::Progress {
                    completed: index + 1,
                    total,
                    seconds,
                });
            }
            Err(error) => {
                result = Err(error);
                break;
            }
        }
    }

    request
        .player
        .set_property("mute", if original_muted { "yes" } else { "no" });
    request.player.set_property("pause", "yes");
    let _ = sender.send(CaptureMessage::Done { result, total });
}

fn capture_one(
    request: &CaptureRequest,
    seconds: f64,
    index: usize,
    cancel: &AtomicBool,
) -> Result<(), String> {
    wait_for_seek(&request.player, seconds, cancel)?;

    if let Some(id) = request.subtitle_id {
        request.player.set_property("sid", &id.to_string());
        request.player.set_property("sub-visibility", "yes");
    } else {
        request.player.set_property("sid", "no");
        request.player.set_property("sub-visibility", "no");
    }

    let extension = request.format.extension();
    request.player.set_property("screenshot-format", extension);
    request
        .player
        .set_property("screenshot-jpeg-quality", &request.quality.to_string());
    request
        .player
        .set_property("screenshot-webp-quality", &request.quality.to_string());

    let path = make_capture_path(
        &request.output_folder,
        &request.video_stem,
        &request.mode,
        index,
        seconds,
        request.format,
    );
    let path_text = path.to_string_lossy();
    request
        .player
        .command(&[
            "screenshot-to-file",
            &path_text,
            if request.subtitle_id.is_some() {
                "subtitles"
            } else {
                "video"
            },
        ])
        .map_err(|error| error.to_string())?;

    let started = Instant::now();
    while !path.exists() {
        if cancel.load(Ordering::Acquire) {
            return Err("任务已取消".to_owned());
        }
        if started.elapsed() > Duration::from_secs(10) {
            return Err(format!("截图文件未生成：{}", path.display()));
        }
        thread::sleep(Duration::from_millis(25));
    }
    Ok(())
}

fn wait_for_seek(player: &Mpv, target_seconds: f64, cancel: &AtomicBool) -> Result<(), String> {
    let previous_frame_info = player
        .get_property_string("video-frame-info")
        .unwrap_or_default();
    let target_text = format!("{target_seconds:.3}");
    player
        .command(&["seek", &target_text, "absolute+exact"])
        .map_err(|error| error.to_string())?;

    let seek_started = Instant::now();
    let deadline = seek_started + Duration::from_secs(30);
    while Instant::now() < deadline {
        if cancel.load(Ordering::Acquire) {
            return Err("任务已取消".to_owned());
        }

        let seeking = player.get_property_flag("seeking").unwrap_or(true);
        let position = player.get_property_double("time-pos").unwrap_or(-1.0);
        let current_frame_info = player
            .get_property_string("video-frame-info")
            .unwrap_or_default();
        let frame_changed =
            !current_frame_info.is_empty() && current_frame_info != previous_frame_info;
        let frame_settled = seek_started.elapsed() > Duration::from_millis(1200);

        if !seeking
            && position >= 0.0
            && (position - target_seconds).abs() <= 0.25
            && (frame_changed || frame_settled)
        {
            thread::sleep(Duration::from_millis(180));
            return Ok(());
        }
        thread::sleep(Duration::from_millis(30));
    }

    Err(format!(
        "等待目标帧超时：{}",
        format_time(target_seconds, true)
    ))
}

pub fn times_over_duration(times: &[f64], duration: f64) -> Option<f64> {
    if !duration.is_finite() || duration <= 0.0 {
        return times.first().copied();
    }
    times.iter().copied().find(|seconds| *seconds > duration)
}

#[cfg(test)]
mod tests {
    use super::times_over_duration;

    #[test]
    fn rejects_times_after_duration() {
        assert_eq!(times_over_duration(&[1.0, 12.5], 12.0), Some(12.5));
    }

    #[test]
    fn accepts_time_equal_to_duration() {
        assert_eq!(times_over_duration(&[6.0, 12.0], 12.0), None);
    }

    #[test]
    fn rejects_times_when_duration_is_unavailable() {
        assert_eq!(times_over_duration(&[1.0, 2.0], f64::NAN), Some(1.0));
        assert_eq!(times_over_duration(&[1.0, 2.0], 0.0), Some(1.0));
    }
}
