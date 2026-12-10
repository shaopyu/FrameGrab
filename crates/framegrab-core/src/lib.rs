use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ImageFormat {
    Png,
    Jpeg,
    Webp,
}

impl ImageFormat {
    pub const ALL: [Self; 3] = [Self::Png, Self::Jpeg, Self::Webp];

    pub fn extension(self) -> &'static str {
        match self {
            Self::Png => "png",
            Self::Jpeg => "jpg",
            Self::Webp => "webp",
        }
    }

    pub fn display_name(self) -> &'static str {
        match self {
            Self::Png => "PNG",
            Self::Jpeg => "JPEG",
            Self::Webp => "WebP",
        }
    }

    pub fn from_display_name(value: &str) -> Self {
        if value.eq_ignore_ascii_case("jpeg") || value.eq_ignore_ascii_case("jpg") {
            Self::Jpeg
        } else if value.eq_ignore_ascii_case("webp") {
            Self::Webp
        } else {
            Self::Png
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ThemeMode {
    System,
    Dark,
    Light,
}

impl ThemeMode {
    pub fn setting_value(self) -> &'static str {
        match self {
            Self::System => "system",
            Self::Dark => "dark",
            Self::Light => "light",
        }
    }

    pub fn from_setting_value(value: &str) -> Self {
        match value {
            "dark" => Self::Dark,
            "light" => Self::Light,
            _ => Self::System,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OutputMode {
    CustomDirectory,
    SourceDirectory,
}

impl OutputMode {
    pub fn setting_value(self) -> &'static str {
        match self {
            Self::CustomDirectory => "custom",
            Self::SourceDirectory => "source",
        }
    }

    pub fn from_setting_value(value: &str) -> Self {
        if value == "source" {
            Self::SourceDirectory
        } else {
            Self::CustomDirectory
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BatchMode {
    Auto,
    Custom,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Settings {
    pub output_folder: PathBuf,
    pub image_format: ImageFormat,
    pub quality: u8,
    pub auto_count: u32,
    pub batch_mode: BatchMode,
    pub theme: ThemeMode,
    pub output_mode: OutputMode,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            output_folder: PathBuf::new(),
            image_format: ImageFormat::Png,
            quality: 92,
            auto_count: 3,
            batch_mode: BatchMode::Auto,
            theme: ThemeMode::System,
            output_mode: OutputMode::CustomDirectory,
        }
    }
}

impl Settings {
    pub fn parse(contents: &str, default_output_folder: PathBuf) -> Self {
        let mut settings = Self {
            output_folder: default_output_folder,
            ..Self::default()
        };

        for raw_line in contents.lines() {
            let line = raw_line.trim_end_matches('\r');
            let Some((key, value)) = line.split_once('=') else {
                continue;
            };
            match key {
                "outputFolder" if !value.is_empty() => {
                    settings.output_folder = PathBuf::from(value);
                }
                "format" => settings.image_format = ImageFormat::from_display_name(value),
                "quality" => {
                    if let Ok(value) = value.parse::<u8>() {
                        settings.quality = value.clamp(1, 100);
                    }
                }
                "autoCount" => {
                    if let Ok(value) = value.parse::<u32>() {
                        settings.auto_count = value.clamp(1, 999);
                    }
                }
                "batchMode" => {
                    settings.batch_mode = if value == "1" {
                        BatchMode::Custom
                    } else {
                        BatchMode::Auto
                    };
                }
                "theme" => settings.theme = ThemeMode::from_setting_value(value),
                "outputMode" => settings.output_mode = OutputMode::from_setting_value(value),
                _ => {}
            }
        }

        settings
    }

    pub fn serialize(&self) -> String {
        format!(
            "outputFolder={}\nformat={}\nquality={}\nautoCount={}\nbatchMode={}\ntheme={}\noutputMode={}\n",
            self.output_folder.to_string_lossy(),
            self.image_format.display_name(),
            self.quality,
            self.auto_count,
            if self.batch_mode == BatchMode::Custom {
                1
            } else {
                0
            },
            self.theme.setting_value(),
            self.output_mode.setting_value(),
        )
    }
}

pub fn format_time(seconds: f64, milliseconds: bool) -> String {
    let seconds = if seconds.is_finite() && seconds >= 0.0 {
        seconds
    } else {
        0.0
    };
    let total_millis = (seconds * 1000.0).round() as u64;
    let hours = total_millis / 3_600_000;
    let minutes = (total_millis / 60_000) % 60;
    let secs = (total_millis / 1_000) % 60;
    let millis = total_millis % 1_000;

    if milliseconds {
        format!("{hours:02}:{minutes:02}:{secs:02}.{millis:03}")
    } else {
        format!("{hours:02}:{minutes:02}:{secs:02}")
    }
}

pub fn parse_time(text: &str) -> Option<f64> {
    let value = text.trim().replace(',', ".");
    if value.is_empty() {
        return None;
    }

    let parts: Vec<&str> = value.split(':').collect();
    if parts.len() > 3 {
        return None;
    }

    fn parse_part(part: &str, allow_fraction: bool) -> Option<f64> {
        if part.is_empty() {
            return None;
        }
        let value = part.parse::<f64>().ok()?;
        if !value.is_finite() || value < 0.0 {
            return None;
        }
        if !allow_fraction && value.fract() != 0.0 {
            return None;
        }
        Some(value)
    }

    match parts.as_slice() {
        [seconds] => parse_part(seconds, true),
        [minutes, seconds] => {
            let minutes = parse_part(minutes, false)?;
            let seconds = parse_part(seconds, true)?;
            (seconds < 60.0).then_some(minutes * 60.0 + seconds)
        }
        [hours, minutes, seconds] => {
            let hours = parse_part(hours, false)?;
            let minutes = parse_part(minutes, false)?;
            let seconds = parse_part(seconds, true)?;
            (minutes < 60.0 && seconds < 60.0).then_some(hours * 3600.0 + minutes * 60.0 + seconds)
        }
        _ => None,
    }
}

/// The automatic capture formula is fixed: duration * i / (N + 1).
pub fn calculate_auto_times(duration_seconds: f64, count: u32) -> Vec<f64> {
    if !duration_seconds.is_finite() || duration_seconds <= 0.0 || count == 0 {
        return Vec::new();
    }
    (1..=count)
        .map(|index| duration_seconds * f64::from(index) / f64::from(count + 1))
        .collect()
}

pub fn sanitize_filename(value: &str) -> String {
    let mut result: String = value
        .chars()
        .map(|ch| {
            if ch < ' ' || matches!(ch, '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*') {
                '_'
            } else {
                ch
            }
        })
        .collect();

    while result.ends_with('.') || result.ends_with(' ') {
        result.pop();
    }
    if result.is_empty() {
        result.push_str("video");
    }
    result
}

pub fn make_capture_path(
    directory: &Path,
    video_stem: &str,
    mode: &str,
    index: usize,
    seconds: f64,
    format: ImageFormat,
) -> PathBuf {
    let safe_stem = sanitize_filename(video_stem);
    let stamp = format_time(seconds, true).replace(':', "-");
    let extension = format.extension();

    let candidate = if index > 0 {
        directory.join(format!("{safe_stem}_{mode}_{index:02}_{stamp}.{extension}"))
    } else {
        directory.join(format!("{safe_stem}_{mode}_{stamp}.{extension}"))
    };
    if !candidate.exists() {
        return candidate;
    }

    let mut suffix = 2_u32;
    loop {
        let candidate = if index > 0 {
            directory.join(format!(
                "{safe_stem}_{mode}_{index:02}_{stamp}_{suffix}.{extension}"
            ))
        } else {
            directory.join(format!("{safe_stem}_{mode}_{stamp}_{suffix}.{extension}"))
        };
        if !candidate.exists() {
            return candidate;
        }
        suffix += 1;
    }
}

pub fn containing_directory(file_path: &Path) -> PathBuf {
    file_path
        .parent()
        .unwrap_or_else(|| Path::new(""))
        .to_path_buf()
}

pub fn ensure_directory(path: &Path) -> std::io::Result<()> {
    if path.is_dir() {
        Ok(())
    } else {
        std::fs::create_dir_all(path)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn near(left: f64, right: f64) -> bool {
        (left - right).abs() <= 1e-6
    }

    #[test]
    fn parses_all_supported_time_forms() {
        assert!(near(parse_time("1:02:03.500").unwrap(), 3723.5));
        assert!(near(parse_time("02:30").unwrap(), 150.0));
        assert!(near(parse_time("12.25").unwrap(), 12.25));
        assert!(near(parse_time(" 1,5 ").unwrap(), 1.5));
        assert!(parse_time("1:99").is_none());
        assert!(parse_time("-1").is_none());
        assert!(parse_time("1:2:3:4").is_none());
    }

    #[test]
    fn calculates_fixed_auto_positions() {
        let times = calculate_auto_times(3600.0, 3);
        assert_eq!(times, vec![900.0, 1800.0, 2700.0]);
        assert!(calculate_auto_times(0.0, 3).is_empty());
        assert!(calculate_auto_times(100.0, 0).is_empty());
    }

    #[test]
    fn formats_and_sanitizes_names() {
        assert_eq!(format_time(3723.5, true), "01:02:03.500");
        assert_eq!(sanitize_filename("a<b>:c?.mp4"), "a_b__c_.mp4");
        assert_eq!(sanitize_filename("..."), "video");
    }

    #[test]
    fn creates_capture_name_shape() {
        let path = make_capture_path(
            Path::new("out"),
            "demo.mp4",
            "auto",
            2,
            75.0,
            ImageFormat::Png,
        );
        assert!(path.ends_with("demo.mp4_auto_02_00-01-15.000.png"));
    }

    #[test]
    fn appends_suffix_on_capture_name_collision() {
        let unique = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .expect("system clock should be after unix epoch")
            .as_nanos();
        let directory = std::env::temp_dir().join(format!(
            "framegrab-capture-collision-{}-{unique}",
            std::process::id()
        ));
        std::fs::create_dir_all(&directory).expect("create temporary capture directory");

        let first = make_capture_path(&directory, "demo", "single", 1, 5.0, ImageFormat::Png);
        std::fs::write(&first, b"capture").expect("create first capture");
        let second = make_capture_path(&directory, "demo", "single", 1, 5.0, ImageFormat::Png);
        assert!(second.ends_with("demo_single_01_00-00-05.000_2.png"));

        std::fs::remove_dir_all(directory).expect("remove temporary capture directory");
    }

    #[test]
    fn settings_round_trip() {
        let settings = Settings {
            output_folder: PathBuf::from("captures"),
            image_format: ImageFormat::Webp,
            quality: 81,
            auto_count: 12,
            batch_mode: BatchMode::Custom,
            theme: ThemeMode::Dark,
            output_mode: OutputMode::SourceDirectory,
        };
        let parsed = Settings::parse(&settings.serialize(), PathBuf::from("fallback"));
        assert_eq!(parsed, settings);
    }
}
