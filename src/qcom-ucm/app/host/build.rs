fn main() {
    #[cfg(target_os = "linux")]
    {
        let mut build = cc::Build::new();
        let mut libs = Vec::new();
        for lib in ["gio-2.0", "gstreamer-app-1.0", "gtk+-3.0"] {
            let library = pkg_config::Config::new()
                .cargo_metadata(false)
                .probe(lib)
                .unwrap();
            build.includes(library.include_paths);
            libs.extend(library.libs);
        }
        build
            .file("src/display.c")
            .file("src/mirror.c")
            .compile("display");
        println!("cargo:rerun-if-changed=src/mirror.h");
        println!("cargo:rerun-if-changed=src/mirror.c");
        for lib in libs {
            println!("cargo:rustc-link-lib={lib}");
        }
        println!("cargo:rerun-if-changed=src/display.c");
    }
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
