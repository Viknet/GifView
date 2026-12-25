use gifview::canvas::Canvas;
use gifview::gif::Decoder;
use std::ffi::{c_char, c_int, CString};
use std::fs::File;
use std::os::unix::ffi::OsStrExt;
use std::time::Instant;

extern "C" {
    /// Runs the application. `path` is the file to open, or null.
    fn gv_shell_main(path: *const c_char) -> c_int;
}

fn main() {
    let args: Vec<_> = std::env::args_os().collect();
    if args.len() == 3 && args[1] == "--bench-decode" {
        return bench_decode(File::open(&args[2]).expect("open"));
    }
    // Arguments never contain NUL bytes.
    let path = args.get(1).map(|a| CString::new(a.as_bytes()).unwrap());
    let path = path.as_ref().map_or(std::ptr::null(), |p| p.as_ptr());
    std::process::exit(unsafe { gv_shell_main(path) });
}

/// Decodes and composes one pass over the file without opening a window.
fn bench_decode(file: File) {
    let start = Instant::now();
    let mut decoder = Decoder::new(file).expect("header");
    let mut canvas = Canvas::new(decoder.width, decoder.height);
    let (mut frames, mut first, mut slowest) = (0u32, 0.0, 0.0f64);
    let mut last = start;
    while let Ok(true) = decoder.advance() {
        canvas.apply(&decoder.frame());
        let now = Instant::now();
        let ms = (now - last).as_secs_f64() * 1e3;
        last = now;
        frames += 1;
        if frames == 1 {
            first = ms;
        }
        slowest = slowest.max(ms);
    }
    let total = start.elapsed().as_secs_f64() * 1e3;
    println!(
        "{frames} frames, first {first:.2} ms, mean {:.2} ms, slowest {slowest:.2} ms, total {total:.0} ms",
        total / frames.max(1) as f64
    );
}
