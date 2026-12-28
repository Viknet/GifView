//! Compiles the platform shell and links it into the binary only.

use std::path::PathBuf;
use std::process::Command;

const SOURCES: [&str; 5] = ["shell", "viewer", "folder", "movie", "presenter"];
const LINUX_SOURCES: [&str; 7] =
    ["shell", "viewer", "toolbar", "folder", "movie", "presenter", "desktop"];
const PROTOCOLS: [&str; 7] = [
    "xdg-shell",
    "viewporter",
    "fractional-scale-v1",
    "xdg-decoration-unstable-v1",
    "cursor-shape-v1",
    "presentation-time",
    "xdg-activation-v1",
];
const FRAMEWORKS: [&str; 3] = ["AppKit", "QuartzCore", "IOSurface"];

fn run(command: &mut Command) {
    let status = command.status().unwrap_or_else(|e| panic!("{command:?}: {e}"));
    assert!(status.success(), "{command:?} failed");
}

fn main() {
    println!("cargo:rerun-if-changed=include");
    let out = PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    match std::env::var("CARGO_CFG_TARGET_OS").unwrap().as_str() {
        "macos" => build_macos(out),
        "linux" => build_linux(out),
        _ => {}
    }
}

fn build_linux(out: PathBuf) {
    println!("cargo:rerun-if-changed=linux");
    println!("cargo:rerun-if-env-changed=GIFVIEW_SANITIZE");
    let packages = ["wayland-client", "wayland-cursor", "xkbcommon", "pangocairo", "dbus-1"];
    let flags = Command::new("pkg-config")
        .arg("--cflags")
        .args(packages)
        .output()
        .expect("pkg-config is needed");
    assert!(
        flags.status.success(),
        "missing development files: {}",
        String::from_utf8_lossy(&flags.stderr)
    );
    let flags = String::from_utf8(flags.stdout).unwrap();

    let mut sources = Vec::new();
    for name in PROTOCOLS {
        let xml = format!("linux/protocols/{name}.xml");
        let (header, code) = (out.join(format!("{name}.h")), out.join(format!("{name}.c")));
        run(Command::new("wayland-scanner").args(["client-header", &xml]).arg(&header));
        run(Command::new("wayland-scanner").args(["private-code", &xml]).arg(&code));
        sources.push((name, code));
    }
    for name in LINUX_SOURCES {
        sources.push((name, format!("linux/{name}.c").into()));
    }
    // For the UI checks: finds memory errors in the shell.
    let sanitize = std::env::var_os("GIFVIEW_SANITIZE").is_some();
    let compiler = std::env::var("CC").unwrap_or("cc".into());
    for (name, source) in sources {
        let object = out.join(name).with_extension("o");
        let mut command = Command::new(&compiler);
        command
            .args(["-c", "-Os", "-std=gnu11", "-D_GNU_SOURCE", "-pthread"])
            .args(["-Wall", "-Wextra", "-Werror", "-Iinclude", "-Ilinux", "-I"])
            .arg(&out)
            .args(flags.split_whitespace());
        if sanitize {
            command.args(["-g", "-fsanitize=address,undefined"]);
        }
        run(command.arg(source).arg("-o").arg(&object));
        println!("cargo:rustc-link-arg-bins={}", object.display());
    }
    if sanitize {
        // By name, because rustc links without the compiler's own libraries.
        println!("cargo:rustc-link-arg-bins=-lasan");
        println!("cargo:rustc-link-arg-bins=-lubsan");
    }
    // Pango, Cairo and D-Bus are loaded while running.
    for library in ["wayland-client", "xkbcommon", "m"] {
        println!("cargo:rustc-link-arg-bins=-l{library}");
    }
}

fn build_macos(out: PathBuf) {
    println!("cargo:rerun-if-changed=macos");
    for name in SOURCES {
        let object = out.join(name).with_extension("o");
        run(Command::new("clang")
            .args(["-c", "-Os", "-fobjc-arc", "-Wall", "-Wextra", "-Werror"])
            .args(["-arch", "arm64", "-mmacosx-version-min=14.0", "-Iinclude"])
            .arg(format!("macos/{name}.m"))
            .arg("-o")
            .arg(&object));
        println!("cargo:rustc-link-arg-bins={}", object.display());
    }
    for framework in FRAMEWORKS {
        println!("cargo:rustc-link-arg-bins=-framework");
        println!("cargo:rustc-link-arg-bins={framework}");
    }
}
