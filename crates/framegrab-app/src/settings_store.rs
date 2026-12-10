use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use directories::{BaseDirs, UserDirs};
use framegrab_core::Settings;

pub fn default_output_folder() -> PathBuf {
    UserDirs::new()
        .and_then(|dirs| dirs.picture_dir().map(Path::to_path_buf))
        .or_else(|| BaseDirs::new().map(|dirs| dirs.home_dir().to_path_buf()))
        .unwrap_or_else(|| PathBuf::from("."))
        .join("FrameGrab")
}

fn settings_dir() -> PathBuf {
    #[cfg(target_os = "windows")]
    {
        if let Some(local) = std::env::var_os("LOCALAPPDATA") {
            return PathBuf::from(local).join("FrameGrab");
        }
    }

    BaseDirs::new()
        .map(|dirs| dirs.config_dir().join("FrameGrab"))
        .unwrap_or_else(|| PathBuf::from(".").join("FrameGrab"))
}

pub fn settings_path() -> PathBuf {
    settings_dir().join("settings.ini")
}

pub fn load() -> Settings {
    let default_output = default_output_folder();
    let path = settings_path();
    match fs::read_to_string(&path) {
        Ok(contents) => Settings::parse(&contents, default_output),
        Err(_) => Settings {
            output_folder: default_output,
            ..Settings::default()
        },
    }
}

pub fn save(settings: &Settings) -> io::Result<()> {
    let path = settings_path();
    let Some(parent) = path.parent() else {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "设置文件缺少父目录",
        ));
    };
    fs::create_dir_all(parent)?;

    let temp_path = path.with_extension("ini.tmp");
    fs::write(&temp_path, settings.serialize())?;

    #[cfg(target_os = "windows")]
    if path.exists() {
        fs::remove_file(&path)?;
    }

    fs::rename(temp_path, path)
}
