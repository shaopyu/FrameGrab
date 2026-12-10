#[cfg(target_os = "windows")]
mod imp {
    use std::ffi::c_void;

    use eframe::{CreationContext, Frame, egui};
    use framegrab_mpv::Mpv;
    use raw_window_handle::{HasWindowHandle, RawWindowHandle, Win32WindowHandle};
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
        pub fn new(cc: &CreationContext<'_>) -> Result<Self, String> {
            let handle = cc
                .window_handle()
                .map_err(|error| format!("获取 Win32 窗口句柄失败：{error}"))?
                .as_raw();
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

        pub fn create_player(&self, _ctx: &egui::Context) -> Result<Mpv, String> {
            Mpv::new(Some(self.hwnd.0 as usize as u64)).map_err(|error| error.to_string())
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

        pub fn paint(
            &mut self,
            _ui: &egui::Ui,
            _rect: egui::Rect,
            _frame: &mut Frame,
            _player: Option<&Mpv>,
        ) -> Result<(), String> {
            Ok(())
        }

        pub fn destroy(&mut self, _gl: Option<&glow::Context>) {}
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

#[cfg(target_os = "linux")]
mod imp {
    use std::ffi::c_void;
    use std::num::NonZeroU32;
    use std::sync::Arc;

    use eframe::{
        CreationContext, Frame, egui,
        glow::{self, HasContext},
    };
    use framegrab_mpv::{MPV_RENDER_UPDATE_FRAME, Mpv};
    use raw_window_handle::{HasDisplayHandle, RawDisplayHandle};

    const INITIAL_TEXTURE_SIZE: i32 = 16;

    pub struct PreviewSurface {
        gl: Arc<glow::Context>,
        framebuffer: glow::Framebuffer,
        texture: glow::Texture,
        texture_id: Option<egui::TextureId>,
        texture_registered: bool,
        rendered_size: (i32, i32),
        target_size: (i32, i32),
        visible: bool,
        needs_render: bool,
        wayland_display: *mut c_void,
        destroyed: bool,
    }

    impl PreviewSurface {
        pub fn new(cc: &CreationContext<'_>) -> Result<Self, String> {
            let display_handle = cc
                .display_handle()
                .map_err(|error| format!("获取 Wayland display 失败：{error}"))?;
            let RawDisplayHandle::Wayland(display) = display_handle.as_raw() else {
                return Err(
                    "当前 Linux 图形会话不是原生 Wayland；FrameGrab 的 Linux 预览需要原生 Wayland（XWayland 仅可用于诊断）"
                        .to_owned(),
                );
            };
            let wayland_display = display.display.as_ptr();
            let gl = cc
                .gl
                .as_ref()
                .ok_or_else(|| "当前 eframe 未使用 glow OpenGL 渲染器".to_owned())?
                .clone();

            let (framebuffer, texture) = unsafe { create_render_target(&gl)? };
            Ok(Self {
                gl,
                framebuffer,
                texture,
                texture_id: None,
                texture_registered: false,
                rendered_size: (INITIAL_TEXTURE_SIZE, INITIAL_TEXTURE_SIZE),
                target_size: (INITIAL_TEXTURE_SIZE, INITIAL_TEXTURE_SIZE),
                visible: false,
                needs_render: true,
                wayland_display,
                destroyed: false,
            })
        }

        pub fn create_player(&self, ctx: &egui::Context) -> Result<Mpv, String> {
            let repaint_ctx = ctx.clone();
            // SAFETY: PreviewSurface is created from eframe's CreationContext and
            // players are created only while eframe has the glow context current.
            unsafe {
                Mpv::new_opengl_wayland(move || repaint_ctx.request_repaint(), self.wayland_display)
            }
            .map_err(|error| error.to_string())
        }

        pub fn update(&mut self, rect: (f32, f32, f32, f32), pixels_per_point: f32, visible: bool) {
            let width = (rect.2 * pixels_per_point).round().max(1.0) as i32;
            let height = (rect.3 * pixels_per_point).round().max(1.0) as i32;
            let max_texture_size = unsafe { self.gl.get_parameter_i32(glow::MAX_TEXTURE_SIZE) };
            let max_texture_size = max_texture_size.max(1);
            let scale = (max_texture_size as f32 / width.max(height) as f32).min(1.0);
            self.target_size = (
                ((width as f32 * scale).round() as i32).max(1),
                ((height as f32 * scale).round() as i32).max(1),
            );

            if self.visible != visible {
                self.visible = visible;
                if visible {
                    self.needs_render = true;
                }
            }
        }

        pub fn paint(
            &mut self,
            ui: &egui::Ui,
            rect: egui::Rect,
            frame: &mut Frame,
            player: Option<&Mpv>,
        ) -> Result<(), String> {
            let Some(player) = player else {
                return Ok(());
            };

            if self.target_size != self.rendered_size {
                unsafe { resize_texture(&self.gl, self.texture, self.target_size)? };
                self.rendered_size = self.target_size;
                self.needs_render = true;
            }

            let texture_id = *self.texture_id.get_or_insert_with(|| {
                self.texture_registered = true;
                frame.register_native_glow_texture(self.texture)
            });

            // SAFETY: eframe keeps the glow OpenGL context current while calling
            // App::update. Advanced control requires update() after every callback,
            // even when the preview is currently hidden.
            let update_flags = unsafe { player.render_context_update() }
                .map_err(|error| format!("更新 libmpv 渲染状态失败：{error}"))?;
            let should_render =
                self.visible && (self.needs_render || update_flags & MPV_RENDER_UPDATE_FRAME != 0);
            if should_render {
                unsafe {
                    render_to_texture(&self.gl, self.framebuffer, self.rendered_size, player)?
                };
                self.needs_render = false;
            }

            if self.visible {
                ui.painter().image(
                    texture_id,
                    rect,
                    egui::Rect::from_min_max(egui::pos2(0.0, 0.0), egui::pos2(1.0, 1.0)),
                    egui::Color32::WHITE,
                );
            }
            Ok(())
        }

        pub fn destroy(&mut self, gl: Option<&glow::Context>) {
            if self.destroyed {
                return;
            }
            if let Some(gl) = gl {
                unsafe {
                    gl.delete_framebuffer(self.framebuffer);
                    if !self.texture_registered {
                        gl.delete_texture(self.texture);
                    }
                }
            }
            self.destroyed = true;
        }
    }

    unsafe fn create_render_target(
        gl: &glow::Context,
    ) -> Result<(glow::Framebuffer, glow::Texture), String> {
        let previous_framebuffer = unsafe { gl.get_parameter_i32(glow::FRAMEBUFFER_BINDING) };
        let previous_texture = unsafe { gl.get_parameter_i32(glow::TEXTURE_BINDING_2D) };

        let texture = match unsafe { gl.create_texture() } {
            Ok(texture) => texture,
            Err(error) => return Err(format!("创建视频纹理失败：{error}")),
        };
        unsafe {
            gl.bind_texture(glow::TEXTURE_2D, Some(texture));
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_MIN_FILTER,
                glow::LINEAR as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_MAG_FILTER,
                glow::LINEAR as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_WRAP_S,
                glow::CLAMP_TO_EDGE as i32,
            );
            gl.tex_parameter_i32(
                glow::TEXTURE_2D,
                glow::TEXTURE_WRAP_T,
                glow::CLAMP_TO_EDGE as i32,
            );
            allocate_texture(gl, INITIAL_TEXTURE_SIZE, INITIAL_TEXTURE_SIZE);
        }

        let framebuffer = match unsafe { gl.create_framebuffer() } {
            Ok(framebuffer) => framebuffer,
            Err(error) => {
                unsafe { gl.delete_texture(texture) };
                unsafe { restore_texture_binding(gl, previous_texture) };
                return Err(format!("创建视频 framebuffer 失败：{error}"));
            }
        };
        unsafe {
            gl.bind_framebuffer(glow::FRAMEBUFFER, Some(framebuffer));
            gl.framebuffer_texture_2d(
                glow::FRAMEBUFFER,
                glow::COLOR_ATTACHMENT0,
                glow::TEXTURE_2D,
                Some(texture),
                0,
            );
            let status = gl.check_framebuffer_status(glow::FRAMEBUFFER);
            if status != glow::FRAMEBUFFER_COMPLETE {
                gl.delete_framebuffer(framebuffer);
                gl.delete_texture(texture);
                gl.bind_framebuffer(
                    glow::FRAMEBUFFER,
                    NonZeroU32::new(previous_framebuffer as u32).map(glow::NativeFramebuffer),
                );
                restore_texture_binding(gl, previous_texture);
                return Err(format!("视频 framebuffer 不完整：0x{status:04X}"));
            }
            gl.bind_framebuffer(
                glow::FRAMEBUFFER,
                NonZeroU32::new(previous_framebuffer as u32).map(glow::NativeFramebuffer),
            );
            restore_texture_binding(gl, previous_texture);
        }
        Ok((framebuffer, texture))
    }

    unsafe fn resize_texture(
        gl: &glow::Context,
        texture: glow::Texture,
        size: (i32, i32),
    ) -> Result<(), String> {
        let previous_texture = unsafe { gl.get_parameter_i32(glow::TEXTURE_BINDING_2D) };
        unsafe {
            gl.bind_texture(glow::TEXTURE_2D, Some(texture));
            allocate_texture(gl, size.0, size.1);
            restore_texture_binding(gl, previous_texture);
        }
        Ok(())
    }

    unsafe fn allocate_texture(gl: &glow::Context, width: i32, height: i32) {
        unsafe {
            gl.tex_image_2d(
                glow::TEXTURE_2D,
                0,
                glow::RGBA8 as i32,
                width,
                height,
                0,
                glow::RGBA,
                glow::UNSIGNED_BYTE,
                glow::PixelUnpackData::Slice(None),
            );
        }
    }

    unsafe fn restore_texture_binding(gl: &glow::Context, previous: i32) {
        unsafe {
            gl.bind_texture(
                glow::TEXTURE_2D,
                NonZeroU32::new(previous as u32).map(glow::NativeTexture),
            );
        }
    }

    unsafe fn render_to_texture(
        gl: &glow::Context,
        framebuffer: glow::Framebuffer,
        size: (i32, i32),
        player: &Mpv,
    ) -> Result<(), String> {
        let previous_framebuffer = unsafe { gl.get_parameter_i32(glow::FRAMEBUFFER_BINDING) };
        let mut previous_viewport = [0_i32; 4];
        let scissor_enabled = unsafe { gl.is_enabled(glow::SCISSOR_TEST) };
        let blend_enabled = unsafe { gl.is_enabled(glow::BLEND) };
        unsafe {
            gl.get_parameter_i32_slice(glow::VIEWPORT, &mut previous_viewport);
            gl.bind_framebuffer(glow::FRAMEBUFFER, Some(framebuffer));
            gl.viewport(0, 0, size.0, size.1);
            gl.disable(glow::SCISSOR_TEST);
            gl.disable(glow::BLEND);
        }

        let render_result = unsafe {
            player.render_opengl(
                framebuffer.0.get() as i32,
                size.0,
                size.1,
                glow::RGBA8 as i32,
                // mpv's OpenGL FBO orientation is already compatible with
                // egui's top-down UV convention.
                false,
            )
        };

        unsafe {
            gl.bind_framebuffer(
                glow::FRAMEBUFFER,
                NonZeroU32::new(previous_framebuffer as u32).map(glow::NativeFramebuffer),
            );
            gl.viewport(
                previous_viewport[0],
                previous_viewport[1],
                previous_viewport[2],
                previous_viewport[3],
            );
            if scissor_enabled {
                gl.enable(glow::SCISSOR_TEST);
            }
            if blend_enabled {
                gl.enable(glow::BLEND);
            }
            gl.bind_buffer(glow::PIXEL_UNPACK_BUFFER, None);
            gl.bind_buffer(glow::ARRAY_BUFFER, None);
            gl.pixel_store_i32(glow::UNPACK_ROW_LENGTH, 0);
            gl.pixel_store_i32(glow::UNPACK_ALIGNMENT, 4);
            gl.active_texture(glow::TEXTURE0);
            gl.bind_texture(glow::TEXTURE_2D, None);
        }

        render_result.map_err(|error| format!("libmpv 渲染视频帧失败：{error}"))?;
        unsafe { player.render_context_report_swap() }
            .map_err(|error| format!("报告视频帧交换失败：{error}"))
    }
}

#[cfg(not(any(target_os = "windows", target_os = "linux")))]
mod imp {
    use eframe::{CreationContext, Frame, egui};
    use framegrab_mpv::Mpv;

    pub struct PreviewSurface;

    impl PreviewSurface {
        pub fn new(_cc: &CreationContext<'_>) -> Result<Self, String> {
            Err("当前平台尚未实现视频预览适配".to_owned())
        }

        pub fn create_player(&self, _ctx: &egui::Context) -> Result<Mpv, String> {
            Err("当前平台尚未实现视频预览适配".to_owned())
        }

        pub fn update(
            &mut self,
            _rect: (f32, f32, f32, f32),
            _pixels_per_point: f32,
            _visible: bool,
        ) {
        }

        pub fn paint(
            &mut self,
            _ui: &egui::Ui,
            _rect: egui::Rect,
            _frame: &mut Frame,
            _player: Option<&Mpv>,
        ) -> Result<(), String> {
            Ok(())
        }

        pub fn destroy(&mut self, _gl: Option<&glow::Context>) {}
    }
}

pub use imp::PreviewSurface;
