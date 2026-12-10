use std::ffi::{CStr, CString, c_char, c_double, c_int, c_void};
#[cfg(target_os = "linux")]
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::{Path, PathBuf};
use std::ptr;

use libloading::Library;
use thiserror::Error;

const MPV_FORMAT_FLAG: c_int = 3;
const MPV_FORMAT_INT64: c_int = 4;
const MPV_FORMAT_DOUBLE: c_int = 5;

const MPV_EVENT_NONE: c_int = 0;
const MPV_EVENT_SHUTDOWN: c_int = 1;
const MPV_EVENT_END_FILE: c_int = 7;
const MPV_EVENT_FILE_LOADED: c_int = 8;

#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_INVALID: c_int = 0;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_API_TYPE: c_int = 1;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_OPENGL_INIT_PARAMS: c_int = 2;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_OPENGL_FBO: c_int = 3;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_FLIP_Y: c_int = 4;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_WL_DISPLAY: c_int = 9;
#[cfg(target_os = "linux")]
const MPV_RENDER_PARAM_ADVANCED_CONTROL: c_int = 10;

#[cfg(target_os = "linux")]
pub const MPV_RENDER_UPDATE_FRAME: u64 = 1;

#[repr(C)]
struct MpvHandle {
    _private: [u8; 0],
}

#[cfg(target_os = "linux")]
#[repr(C)]
struct MpvRenderContext {
    _private: [u8; 0],
}

#[repr(C)]
struct MpvEvent {
    event_id: c_int,
    error: c_int,
    reply_userdata: u64,
    data: *mut c_void,
}

#[repr(C)]
struct MpvEventEndFile {
    reason: c_int,
    error: c_int,
    playlist_entry_id: i64,
    playlist_insert_id: i64,
    playlist_insert_num_entries: c_int,
}

#[cfg(target_os = "linux")]
#[repr(C)]
struct MpvRenderParam {
    param_type: c_int,
    data: *mut c_void,
}

#[cfg(target_os = "linux")]
#[repr(C)]
struct MpvOpenGlInitParams {
    get_proc_address: Option<unsafe extern "C" fn(*mut c_void, *const c_char) -> *mut c_void>,
    get_proc_address_ctx: *mut c_void,
}

#[cfg(target_os = "linux")]
#[repr(C)]
struct MpvOpenGlFbo {
    fbo: c_int,
    width: c_int,
    height: c_int,
    internal_format: c_int,
}

type MpvCreate = unsafe extern "C" fn() -> *mut MpvHandle;
type MpvInitialize = unsafe extern "C" fn(*mut MpvHandle) -> c_int;
type MpvTerminateDestroy = unsafe extern "C" fn(*mut MpvHandle);
type MpvSetOptionString =
    unsafe extern "C" fn(*mut MpvHandle, *const c_char, *const c_char) -> c_int;
type MpvSetPropertyString =
    unsafe extern "C" fn(*mut MpvHandle, *const c_char, *const c_char) -> c_int;
type MpvGetProperty =
    unsafe extern "C" fn(*mut MpvHandle, *const c_char, c_int, *mut c_void) -> c_int;
type MpvGetPropertyString = unsafe extern "C" fn(*mut MpvHandle, *const c_char) -> *mut c_char;
type MpvFree = unsafe extern "C" fn(*mut c_void);
type MpvCommand = unsafe extern "C" fn(*mut MpvHandle, *const *const c_char) -> c_int;
type MpvWaitEvent = unsafe extern "C" fn(*mut MpvHandle, c_double) -> *mut MpvEvent;
type MpvWakeup = unsafe extern "C" fn(*mut MpvHandle);
type MpvErrorString = unsafe extern "C" fn(c_int) -> *const c_char;
#[cfg(target_os = "linux")]
type MpvRenderContextCreate =
    unsafe extern "C" fn(*mut *mut MpvRenderContext, *mut MpvHandle, *mut MpvRenderParam) -> c_int;
#[cfg(target_os = "linux")]
type MpvRenderContextSetUpdateCallback = unsafe extern "C" fn(
    *mut MpvRenderContext,
    Option<unsafe extern "C" fn(*mut c_void)>,
    *mut c_void,
);
#[cfg(target_os = "linux")]
type MpvRenderContextUpdate = unsafe extern "C" fn(*mut MpvRenderContext) -> u64;
#[cfg(target_os = "linux")]
type MpvRenderContextRender =
    unsafe extern "C" fn(*mut MpvRenderContext, *mut MpvRenderParam) -> c_int;
#[cfg(target_os = "linux")]
type MpvRenderContextReportSwap = unsafe extern "C" fn(*mut MpvRenderContext);
#[cfg(target_os = "linux")]
type MpvRenderContextFree = unsafe extern "C" fn(*mut MpvRenderContext);

struct MpvApi {
    _library: Library,
    create: MpvCreate,
    initialize: MpvInitialize,
    terminate_destroy: MpvTerminateDestroy,
    set_option_string: MpvSetOptionString,
    set_property_string: MpvSetPropertyString,
    get_property: MpvGetProperty,
    get_property_string: MpvGetPropertyString,
    free: MpvFree,
    command: MpvCommand,
    wait_event: MpvWaitEvent,
    wakeup: MpvWakeup,
    error_string: MpvErrorString,
    #[cfg(target_os = "linux")]
    render_context_create: MpvRenderContextCreate,
    #[cfg(target_os = "linux")]
    render_context_set_update_callback: MpvRenderContextSetUpdateCallback,
    #[cfg(target_os = "linux")]
    render_context_update: MpvRenderContextUpdate,
    #[cfg(target_os = "linux")]
    render_context_render: MpvRenderContextRender,
    #[cfg(target_os = "linux")]
    render_context_report_swap: MpvRenderContextReportSwap,
    #[cfg(target_os = "linux")]
    render_context_free: MpvRenderContextFree,
}

impl MpvApi {
    fn load() -> Result<Self, MpvError> {
        let library = load_library()?;
        unsafe {
            let create = *library.get::<MpvCreate>(b"mpv_create\0")?;
            let initialize = *library.get::<MpvInitialize>(b"mpv_initialize\0")?;
            let terminate_destroy =
                *library.get::<MpvTerminateDestroy>(b"mpv_terminate_destroy\0")?;
            let set_option_string =
                *library.get::<MpvSetOptionString>(b"mpv_set_option_string\0")?;
            let set_property_string =
                *library.get::<MpvSetPropertyString>(b"mpv_set_property_string\0")?;
            let get_property = *library.get::<MpvGetProperty>(b"mpv_get_property\0")?;
            let get_property_string =
                *library.get::<MpvGetPropertyString>(b"mpv_get_property_string\0")?;
            let free = *library.get::<MpvFree>(b"mpv_free\0")?;
            let command = *library.get::<MpvCommand>(b"mpv_command\0")?;
            let wait_event = *library.get::<MpvWaitEvent>(b"mpv_wait_event\0")?;
            let wakeup = *library.get::<MpvWakeup>(b"mpv_wakeup\0")?;
            let error_string = *library.get::<MpvErrorString>(b"mpv_error_string\0")?;
            #[cfg(target_os = "linux")]
            let render_context_create =
                *library.get::<MpvRenderContextCreate>(b"mpv_render_context_create\0")?;
            #[cfg(target_os = "linux")]
            let render_context_set_update_callback = *library
                .get::<MpvRenderContextSetUpdateCallback>(
                    b"mpv_render_context_set_update_callback\0",
                )?;
            #[cfg(target_os = "linux")]
            let render_context_update =
                *library.get::<MpvRenderContextUpdate>(b"mpv_render_context_update\0")?;
            #[cfg(target_os = "linux")]
            let render_context_render =
                *library.get::<MpvRenderContextRender>(b"mpv_render_context_render\0")?;
            #[cfg(target_os = "linux")]
            let render_context_report_swap =
                *library.get::<MpvRenderContextReportSwap>(b"mpv_render_context_report_swap\0")?;
            #[cfg(target_os = "linux")]
            let render_context_free =
                *library.get::<MpvRenderContextFree>(b"mpv_render_context_free\0")?;

            Ok(Self {
                _library: library,
                create,
                initialize,
                terminate_destroy,
                set_option_string,
                set_property_string,
                get_property,
                get_property_string,
                free,
                command,
                wait_event,
                wakeup,
                error_string,
                #[cfg(target_os = "linux")]
                render_context_create,
                #[cfg(target_os = "linux")]
                render_context_set_update_callback,
                #[cfg(target_os = "linux")]
                render_context_update,
                #[cfg(target_os = "linux")]
                render_context_render,
                #[cfg(target_os = "linux")]
                render_context_report_swap,
                #[cfg(target_os = "linux")]
                render_context_free,
            })
        }
    }
}

fn candidate_library_paths() -> Vec<PathBuf> {
    let mut paths = Vec::new();
    if let Ok(value) = std::env::var("LIBMPV_PATH") {
        if !value.is_empty() {
            paths.push(PathBuf::from(value));
        }
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            #[cfg(target_os = "windows")]
            paths.push(dir.join("libmpv-2.dll"));
            #[cfg(target_os = "linux")]
            paths.extend([
                dir.join("libmpv.so.2"),
                dir.join("libmpv.so.1"),
                dir.join("libmpv.so"),
            ]);
            #[cfg(target_os = "macos")]
            paths.push(dir.join("libmpv.dylib"));
        }
    }

    #[cfg(target_os = "windows")]
    paths.extend(["libmpv-2.dll", "libmpv.dll"].map(PathBuf::from));
    #[cfg(target_os = "linux")]
    paths.extend(["libmpv.so.2", "libmpv.so.1", "libmpv.so"].map(PathBuf::from));
    #[cfg(target_os = "macos")]
    paths.extend(["libmpv.dylib", "libmpv.2.dylib"].map(PathBuf::from));
    paths
}

fn load_library() -> Result<Library, MpvError> {
    let mut errors = Vec::new();
    for path in candidate_library_paths() {
        match unsafe { Library::new(&path) } {
            Ok(library) => return Ok(library),
            Err(error) => errors.push(format!("{}: {error}", path.display())),
        }
    }
    Err(MpvError::LibraryNotFound(errors.join("\n")))
}

#[derive(Debug, Error)]
pub enum MpvError {
    #[error("无法加载 libmpv。请将动态库放在程序目录，或设置 LIBMPV_PATH。\n{0}")]
    LibraryNotFound(String),
    #[error("libmpv 缺少符号：{0}")]
    MissingSymbol(#[from] libloading::Error),
    #[error("libmpv 创建失败")]
    CreateFailed,
    #[error("libmpv 初始化失败：{0}")]
    InitializeFailed(String),
    #[error("libmpv 渲染上下文创建失败：{0}")]
    RenderContextFailed(String),
    #[error("当前播放器未创建 OpenGL 渲染上下文")]
    RenderContextUnavailable,
    #[error("Linux OpenGL 加载器初始化失败：{0}")]
    OpenGlLoaderFailed(String),
    #[error("libmpv 调用失败：{0}")]
    CallFailed(String),
}

#[derive(Debug, Clone)]
pub enum Event {
    None,
    Shutdown,
    FileLoaded,
    EndFileError(String),
}

#[derive(Clone, Copy)]
enum OutputMode {
    NativeWindow(Option<u64>),
    #[cfg(target_os = "linux")]
    OpenGlWayland,
}

#[cfg(target_os = "linux")]
struct RenderUpdateCallback {
    notify: Box<dyn Fn() + Send + Sync>,
}

#[cfg(target_os = "linux")]
struct MpvRenderState {
    context: *mut MpvRenderContext,
    _callback: Option<Box<RenderUpdateCallback>>,
}

#[cfg(target_os = "linux")]
struct OpenGlProcLoader {
    _egl: Library,
    egl_get_proc_address: unsafe extern "C" fn(*const c_char) -> *mut c_void,
}

#[cfg(target_os = "linux")]
impl OpenGlProcLoader {
    fn new() -> Result<Self, MpvError> {
        let mut errors = Vec::new();
        for name in ["libEGL.so.1", "libEGL.so"] {
            match unsafe { Library::new(name) } {
                Ok(egl) => {
                    let symbol = unsafe {
                        egl.get::<unsafe extern "C" fn(*const c_char) -> *mut c_void>(
                            b"eglGetProcAddress\0",
                        )
                    }
                    .map_err(|error| {
                        MpvError::OpenGlLoaderFailed(format!(
                            "{name}: 缺少 eglGetProcAddress：{error}"
                        ))
                    })?;
                    let egl_get_proc_address = *symbol;
                    return Ok(Self {
                        _egl: egl,
                        egl_get_proc_address,
                    });
                }
                Err(error) => errors.push(format!("{name}: {error}")),
            }
        }
        Err(MpvError::OpenGlLoaderFailed(errors.join("\n")))
    }
}

#[cfg(target_os = "linux")]
unsafe extern "C" fn load_gl_proc_address(
    callback_ctx: *mut c_void,
    name: *const c_char,
) -> *mut c_void {
    if callback_ctx.is_null() || name.is_null() {
        return ptr::null_mut();
    }

    let loader = unsafe { &*callback_ctx.cast::<OpenGlProcLoader>() };
    let address = unsafe { (loader.egl_get_proc_address)(name) };
    if !address.is_null() {
        return address;
    }

    // Some Mesa/GLVND core entry points are exported directly instead of being
    // returned by eglGetProcAddress.
    unsafe { libc::dlsym(libc::RTLD_DEFAULT, name) }
}

#[cfg(target_os = "linux")]
unsafe extern "C" fn render_update_callback(callback_ctx: *mut c_void) {
    if callback_ctx.is_null() {
        return;
    }

    let callback = unsafe { &*callback_ctx.cast::<RenderUpdateCallback>() };
    let _ = catch_unwind(AssertUnwindSafe(|| (callback.notify)()));
}

pub struct Mpv {
    api: MpvApi,
    handle: *mut MpvHandle,
    #[cfg(target_os = "linux")]
    render_state: Option<MpvRenderState>,
    #[cfg(target_os = "linux")]
    opengl_loader: Option<Box<OpenGlProcLoader>>,
}

unsafe impl Send for Mpv {}
unsafe impl Sync for Mpv {}

impl Mpv {
    pub fn new(wid: Option<u64>) -> Result<Self, MpvError> {
        Self::create(OutputMode::NativeWindow(wid))
    }

    #[cfg(target_os = "linux")]
    /// Create a player backed by an externally rendered OpenGL texture.
    ///
    /// # Safety
    ///
    /// `wl_display` must point to the live Wayland display used by the current
    /// OpenGL context, and the calling thread must have that OpenGL context
    /// current for the duration of this call.
    pub unsafe fn new_opengl_wayland<F>(
        notify: F,
        wl_display: *mut c_void,
    ) -> Result<Self, MpvError>
    where
        F: Fn() + Send + Sync + 'static,
    {
        let mut player = Self::create(OutputMode::OpenGlWayland)?;
        let loader = Box::new(OpenGlProcLoader::new()?);
        let render_context = unsafe {
            player.create_render_context(
                &*loader as *const OpenGlProcLoader as *mut c_void,
                wl_display,
            )?
        };
        let mut callback = Box::new(RenderUpdateCallback {
            notify: Box::new(notify),
        });
        let callback_ptr = (&mut *callback as *mut RenderUpdateCallback).cast::<c_void>();
        unsafe {
            (player.api.render_context_set_update_callback)(
                render_context,
                Some(render_update_callback),
                callback_ptr,
            );
        }
        player.opengl_loader = Some(loader);
        player.render_state = Some(MpvRenderState {
            context: render_context,
            _callback: Some(callback),
        });
        Ok(player)
    }

    fn create(output: OutputMode) -> Result<Self, MpvError> {
        let api = MpvApi::load()?;
        let handle = unsafe { (api.create)() };
        if handle.is_null() {
            return Err(MpvError::CreateFailed);
        }

        let player = Self {
            api,
            handle,
            #[cfg(target_os = "linux")]
            render_state: None,
            #[cfg(target_os = "linux")]
            opengl_loader: None,
        };
        player.set_builtin_options(output);
        let result = unsafe { (player.api.initialize)(player.handle) };
        if result < 0 {
            return Err(MpvError::InitializeFailed(player.error_text(result)));
        }
        let _ = player.set_property("osd-level", "0");
        let _ = player.set_property("osd-duration", "0");
        let _ = player.set_property("osd-playing-msg", "");
        let _ = player.set_property("osd-status-msg", "");
        Ok(player)
    }

    fn set_builtin_options(&self, output: OutputMode) {
        for (name, value) in [
            ("config", "no"),
            ("terminal", "no"),
            ("idle", "yes"),
            ("keep-open", "yes"),
            ("input-default-bindings", "no"),
            ("input-vo-keyboard", "no"),
            ("input-cursor", "no"),
            ("osc", "no"),
            ("osd-level", "0"),
            ("osd-on-seek", "no"),
            ("border", "no"),
            ("cursor-autohide", "no"),
            ("sub-auto", "no"),
            ("audio-file-auto", "no"),
            ("load-scripts", "no"),
            ("ytdl", "no"),
            ("pause", "yes"),
            ("volume", "70"),
            ("sid", "no"),
            ("sub-visibility", "no"),
            ("hwdec", "auto-safe"),
            ("target-colorspace-hint", "auto"),
            ("hdr-compute-peak", "auto"),
            ("screenshot-sw", "no"),
            ("screenshot-format", "png"),
            ("screenshot-tag-colorspace", "no"),
            ("screenshot-high-bit-depth", "no"),
            ("screenshot-jpeg-quality", "92"),
            ("screenshot-webp-quality", "90"),
            ("screenshot-jpeg-source-chroma", "no"),
        ] {
            let _ = self.set_option(name, value);
        }

        match output {
            OutputMode::NativeWindow(wid) => {
                let _ = self.set_option("force-window", "yes");
                let _ = self.set_option("vo", "gpu-next");
                #[cfg(target_os = "windows")]
                {
                    let _ = self.set_option("gpu-api", "d3d11");
                    let _ = self.set_option("gpu-context", "d3d11");
                }
                #[cfg(target_os = "linux")]
                {
                    let _ = self.set_option("gpu-api", "auto");
                    let _ = self.set_option("gpu-context", "auto");
                }
                #[cfg(target_os = "macos")]
                {
                    let _ = self.set_option("gpu-api", "opengl");
                    let _ = self.set_option("gpu-context", "cocoa");
                }
                if let Some(wid) = wid {
                    let _ = self.set_option("wid", &wid.to_string());
                }
            }
            #[cfg(target_os = "linux")]
            OutputMode::OpenGlWayland => {
                let _ = self.set_option("force-window", "no");
                let _ = self.set_option("vo", "libmpv");
                let _ = self.set_option("gpu-api", "opengl");
                let _ = self.set_option("gpu-context", "wayland");
            }
        }
    }

    #[cfg(target_os = "linux")]
    unsafe fn create_render_context(
        &mut self,
        get_proc_address_ctx: *mut c_void,
        wl_display: *mut c_void,
    ) -> Result<*mut MpvRenderContext, MpvError> {
        let api_type = c"opengl";
        let mut init_params = MpvOpenGlInitParams {
            get_proc_address: Some(load_gl_proc_address),
            get_proc_address_ctx,
        };
        let mut advanced_control: c_int = 1;
        let mut params = vec![
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_API_TYPE,
                data: api_type.as_ptr().cast_mut().cast(),
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_OPENGL_INIT_PARAMS,
                data: (&mut init_params as *mut MpvOpenGlInitParams).cast(),
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_ADVANCED_CONTROL,
                data: (&mut advanced_control as *mut c_int).cast(),
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_WL_DISPLAY,
                data: wl_display,
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_INVALID,
                data: ptr::null_mut(),
            },
        ];
        let mut render_context = ptr::null_mut();
        let result = unsafe {
            (self.api.render_context_create)(&mut render_context, self.handle, params.as_mut_ptr())
        };
        if result < 0 {
            return Err(MpvError::RenderContextFailed(self.error_text(result)));
        }
        if render_context.is_null() {
            return Err(MpvError::RenderContextFailed(
                "libmpv 返回了空渲染上下文".to_owned(),
            ));
        }
        Ok(render_context)
    }

    /// Ask libmpv whether a new frame or renderer reconfiguration is pending.
    ///
    /// # Safety
    ///
    /// The same current OpenGL context used to create this player must be
    /// current on the calling thread.
    #[cfg(target_os = "linux")]
    pub unsafe fn render_context_update(&self) -> Result<u64, MpvError> {
        let state = self
            .render_state
            .as_ref()
            .ok_or(MpvError::RenderContextUnavailable)?;
        Ok(unsafe { (self.api.render_context_update)(state.context) })
    }

    /// Render the current frame into an OpenGL framebuffer.
    ///
    /// # Safety
    ///
    /// The same current OpenGL context used to create this player must be
    /// current on the calling thread. `fbo` must be complete and have the
    /// supplied dimensions and internal format.
    #[cfg(target_os = "linux")]
    pub unsafe fn render_opengl(
        &self,
        fbo: c_int,
        width: c_int,
        height: c_int,
        internal_format: c_int,
        flip_y: bool,
    ) -> Result<(), MpvError> {
        let state = self
            .render_state
            .as_ref()
            .ok_or(MpvError::RenderContextUnavailable)?;
        let mut framebuffer = MpvOpenGlFbo {
            fbo,
            width,
            height,
            internal_format,
        };
        let mut flip: c_int = i32::from(flip_y);
        let mut params = [
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_OPENGL_FBO,
                data: (&mut framebuffer as *mut MpvOpenGlFbo).cast(),
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_FLIP_Y,
                data: (&mut flip as *mut c_int).cast(),
            },
            MpvRenderParam {
                param_type: MPV_RENDER_PARAM_INVALID,
                data: ptr::null_mut(),
            },
        ];
        let result =
            unsafe { (self.api.render_context_render)(state.context, params.as_mut_ptr()) };
        if result < 0 {
            Err(MpvError::CallFailed(self.error_text(result)))
        } else {
            Ok(())
        }
    }

    /// Report that the rendered frame was presented.
    ///
    /// # Safety
    ///
    /// The same current OpenGL context used to create this player must be
    /// current on the calling thread.
    #[cfg(target_os = "linux")]
    pub unsafe fn render_context_report_swap(&self) -> Result<(), MpvError> {
        let state = self
            .render_state
            .as_ref()
            .ok_or(MpvError::RenderContextUnavailable)?;
        unsafe { (self.api.render_context_report_swap)(state.context) };
        Ok(())
    }

    pub fn set_option(&self, name: &str, value: &str) -> bool {
        let Ok(name) = CString::new(name) else {
            return false;
        };
        let Ok(value) = CString::new(value) else {
            return false;
        };
        unsafe { (self.api.set_option_string)(self.handle, name.as_ptr(), value.as_ptr()) >= 0 }
    }

    pub fn set_property(&self, name: &str, value: &str) -> bool {
        let Ok(name) = CString::new(name) else {
            return false;
        };
        let Ok(value) = CString::new(value) else {
            return false;
        };
        unsafe { (self.api.set_property_string)(self.handle, name.as_ptr(), value.as_ptr()) >= 0 }
    }

    pub fn get_property_string(&self, name: &str) -> Option<String> {
        let name = CString::new(name).ok()?;
        let raw = unsafe { (self.api.get_property_string)(self.handle, name.as_ptr()) };
        if raw.is_null() {
            return None;
        }
        let value = unsafe { CStr::from_ptr(raw) }
            .to_string_lossy()
            .into_owned();
        unsafe { (self.api.free)(raw.cast()) };
        Some(value)
    }

    pub fn get_property_double(&self, name: &str) -> Option<f64> {
        let name = CString::new(name).ok()?;
        let mut value = 0.0_f64;
        let result = unsafe {
            (self.api.get_property)(
                self.handle,
                name.as_ptr(),
                MPV_FORMAT_DOUBLE,
                (&mut value as *mut f64).cast(),
            )
        };
        (result >= 0).then_some(value)
    }

    pub fn get_property_flag(&self, name: &str) -> Option<bool> {
        let name = CString::new(name).ok()?;
        let mut value: c_int = 0;
        let result = unsafe {
            (self.api.get_property)(
                self.handle,
                name.as_ptr(),
                MPV_FORMAT_FLAG,
                (&mut value as *mut c_int).cast(),
            )
        };
        (result >= 0).then_some(value != 0)
    }

    pub fn get_property_i64(&self, name: &str) -> Option<i64> {
        let name = CString::new(name).ok()?;
        let mut value: i64 = 0;
        let result = unsafe {
            (self.api.get_property)(
                self.handle,
                name.as_ptr(),
                MPV_FORMAT_INT64,
                (&mut value as *mut i64).cast(),
            )
        };
        (result >= 0).then_some(value)
    }

    pub fn command(&self, args: &[&str]) -> Result<(), MpvError> {
        let mut values = Vec::with_capacity(args.len());
        for arg in args {
            values.push(
                CString::new(*arg)
                    .map_err(|_| MpvError::CallFailed("命令参数包含 NUL 字符".to_owned()))?,
            );
        }
        let mut pointers: Vec<*const c_char> = values.iter().map(|value| value.as_ptr()).collect();
        pointers.push(ptr::null());
        let result = unsafe { (self.api.command)(self.handle, pointers.as_ptr()) };
        if result < 0 {
            Err(MpvError::CallFailed(self.error_text(result)))
        } else {
            Ok(())
        }
    }

    pub fn load_file(&self, path: &Path) -> Result<(), MpvError> {
        let path = path.to_string_lossy();
        self.command(&["loadfile", &path, "replace"])
    }

    pub fn wait_event(&self, timeout_seconds: f64) -> Event {
        let event = unsafe { (self.api.wait_event)(self.handle, timeout_seconds) };
        if event.is_null() {
            return Event::None;
        }
        let event = unsafe { &*event };
        match event.event_id {
            MPV_EVENT_NONE => Event::None,
            MPV_EVENT_SHUTDOWN => Event::Shutdown,
            MPV_EVENT_FILE_LOADED => Event::FileLoaded,
            MPV_EVENT_END_FILE => {
                let data = if event.data.is_null() {
                    None
                } else {
                    Some(unsafe { &*(event.data.cast::<MpvEventEndFile>()) })
                };
                let code = data.map(|data| data.error).unwrap_or(event.error);
                if code < 0 {
                    Event::EndFileError(self.error_text(code))
                } else {
                    Event::None
                }
            }
            _ => Event::None,
        }
    }

    pub fn wakeup(&self) {
        unsafe { (self.api.wakeup)(self.handle) };
    }

    pub fn error_text(&self, error: c_int) -> String {
        let raw = unsafe { (self.api.error_string)(error) };
        if raw.is_null() {
            return format!("错误码 {error}");
        }
        unsafe { CStr::from_ptr(raw) }
            .to_string_lossy()
            .into_owned()
    }
}

impl Drop for Mpv {
    fn drop(&mut self) {
        #[cfg(target_os = "linux")]
        if let Some(state) = self.render_state.take() {
            unsafe {
                (self.api.render_context_set_update_callback)(state.context, None, ptr::null_mut());
                (self.api.render_context_free)(state.context);
            }
            drop(state);
        }
        if !self.handle.is_null() {
            unsafe { (self.api.terminate_destroy)(self.handle) };
            self.handle = ptr::null_mut();
        }
    }
}
