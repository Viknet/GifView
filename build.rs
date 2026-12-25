//! Compiles the platform shell and links it into the binary only.

use std::path::PathBuf;
use std::process::Command;

const SOURCES: [&str; 5] = ["shell", "viewer", "folder", "movie", "presenter"];
const FRAMEWORKS: [&str; 3] = ["AppKit", "QuartzCore", "IOSurface"];

fn run(command: &mut Command) {
    let status = command.status().unwrap_or_else(|e| panic!("{command:?}: {e}"));
    assert!(status.success(), "{command:?} failed");
}

fn main() {
    println!("cargo:rerun-if-changed=macos");
    println!("cargo:rerun-if-changed=include");
    if std::env::var("CARGO_CFG_TARGET_OS").unwrap() != "macos" {
        return;
    }
    let out = PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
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
