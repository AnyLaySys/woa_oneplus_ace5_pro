fn main() {
    #[cfg(windows)]
    winresource::WindowsResource::new()
        .set_icon("../AppIcon.ico")
        .set("ProductName", "USB")
        .set("FileDescription", "USB")
        .compile()
        .unwrap();
    println!("cargo:rerun-if-changed=../AppIcon.ico");
    println!("cargo:rerun-if-changed=../AppIcon.png");
}
