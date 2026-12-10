fn main() {
    #[cfg(windows)]
    {
        let mut resource = winresource::WindowsResource::new();
        resource.set_icon("../../resources/app.ico");
        resource.set("FileDescription", "帧取 FrameGrab");
        resource.set("ProductName", "帧取 FrameGrab");
        resource.set("OriginalFilename", "FrameGrab.exe");
        resource.set("FileVersion", "1.0.3.0");
        resource.set("ProductVersion", "1.0.3.0");
        resource
            .compile()
            .expect("failed to embed Windows resources");
    }
}
