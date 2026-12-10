#[cfg(target_os = "windows")]
mod imp {
    use std::ffi::c_void;

    use raw_window_handle::{RawWindowHandle, Win32WindowHandle};
    use windows::Win32::Foundation::HWND;
    use windows::Win32::UI::WindowsAndMessaging::{
        CreateWindowExW, DestroyWindow, SW_HIDE, SW_SHOW, SWP_NOACTIVATE, SetWindowPos, ShowWindow,
        WINDOW_EX_STYLE, WINDOW_STYLE, WS_CHILD, WS_CLIPSIBLINGS, WS_VISIBLE,
    };
    use windows::core::w;

    pub struct PreviewSurface {
        hwnd: HWND,
        visible: bool,
        last_rect: Option<(i32, i32, i32, i32)>,
    }

    impl PreviewSurface {
        pub fn new(handle: RawWindowHandle) -> Result<Self, String> {
            let RawWindowHandle::Win32(Win32WindowHandle { hwnd, .. }) = handle else {
                return Err("当前窗口不是 Win32 窗口，无法嵌入 libmpv".to_owned());
            };
            let parent = HWND(hwnd.get() as *mut c_void);

            let class = w!("STATIC");
            let text = w!("");
            let style = WINDOW_STYLE(WS_CHILD.0 | WS_VISIBLE.0 | WS_CLIPSIBLINGS.0);
            let child = unsafe {
                CreateWindowExW(
                    WINDOW_EX_STYLE(0),
                    class,
                    text,
                    style,
                    0,
                    0,
                    1,
                    1,
                    Some(parent),
                    None,
                    None,
                    Some(std::ptr::null()),
                )
            }
            .map_err(|error| format!("创建预览窗口失败：{error}"))?;

            unsafe {
                let _: bool = ShowWindow(child, SW_HIDE).as_bool();
            }

            Ok(Self {
                hwnd: child,
                visible: false,
                last_rect: None,
            })
        }

        pub fn window_id(&self) -> u64 {
            self.hwnd.0 as usize as u64
        }

        pub fn update(&mut self, rect: (f32, f32, f32, f32), pixels_per_point: f32, visible: bool) {
            let x = (rect.0 * pixels_per_point).round() as i32;
            let y = (rect.1 * pixels_per_point).round() as i32;
            let width = (rect.2 * pixels_per_point).round().max(1.0) as i32;
            let height = (rect.3 * pixels_per_point).round().max(1.0) as i32;

            if self.last_rect != Some((x, y, width, height)) {
                unsafe {
                    let _ = SetWindowPos(self.hwnd, None, x, y, width, height, SWP_NOACTIVATE);
                }
                self.last_rect = Some((x, y, width, height));
            }

            if self.visible != visible {
                unsafe {
                    let command = if visible { SW_SHOW } else { SW_HIDE };
                    let _: bool = ShowWindow(self.hwnd, command).as_bool();
                }
                self.visible = visible;
            }
        }
    }

    impl Drop for PreviewSurface {
        fn drop(&mut self) {
            if !self.hwnd.0.is_null() {
                unsafe {
                    let _ = DestroyWindow(self.hwnd);
                }
                self.hwnd = HWND(std::ptr::null_mut());
            }
        }
    }
}

#[cfg(not(target_os = "windows"))]
mod imp {
    pub struct PreviewSurface;

    impl PreviewSurface {
        pub fn new(_handle: RawWindowHandle) -> Result<Self, String> {
            Err("当前重构版本尚未实现该平台的预览窗口适配".to_owned())
        }

        pub fn window_id(&self) -> u64 {
            0
        }

        pub fn update(
            &mut self,
            _rect: (f32, f32, f32, f32),
            _pixels_per_point: f32,
            _visible: bool,
        ) {
        }
    }
}

pub use imp::PreviewSurface;
