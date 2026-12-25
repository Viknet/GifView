//! Compares composed frames with Apple's decoder on real files.
//!
//! Reads every GIF in $GIF_SAMPLES (default ../rgif/gifs) and checks up to
//! $GIF_FRAMES (default 300) frames of each.
#![cfg(target_os = "macos")]

use gifview::canvas::Canvas;
use gifview::gif::Decoder;
use std::ffi::c_void;
use std::fs::File;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};

type Ref = *const c_void;

#[repr(C)]
struct CGRect([f64; 4]);

#[link(name = "CoreFoundation", kind = "framework")]
extern "C" {
    fn CFURLCreateFromFileSystemRepresentation(a: Ref, p: *const u8, n: isize, dir: u8) -> Ref;
    fn CFRelease(r: Ref);
}
#[link(name = "ImageIO", kind = "framework")]
extern "C" {
    fn CGImageSourceCreateWithURL(url: Ref, options: Ref) -> Ref;
    fn CGImageSourceGetCount(s: Ref) -> usize;
    fn CGImageSourceCreateImageAtIndex(s: Ref, i: usize, options: Ref) -> Ref;
}
#[link(name = "CoreGraphics", kind = "framework")]
extern "C" {
    fn CGImageGetColorSpace(i: Ref) -> Ref;
    fn CGBitmapContextCreate(
        data: *mut u32, w: usize, h: usize, bits: usize, stride: usize, space: Ref, info: u32,
    ) -> Ref;
    fn CGContextDrawImage(c: Ref, r: CGRect, i: Ref);
}

unsafe fn reference(source: Ref, index: usize, w: usize, h: usize) -> Vec<u32> {
    let mut pixels = vec![0u32; w * h];
    let image = CGImageSourceCreateImageAtIndex(source, index, std::ptr::null());
    assert!(!image.is_null(), "ImageIO failed on frame {index}");
    // Premultiplied first, 32-bit little endian: BGRA. Using the image's own
    // color space avoids any conversion.
    let space = CGImageGetColorSpace(image);
    let context = CGBitmapContextCreate(pixels.as_mut_ptr(), w, h, 8, w * 4, space, 2 | 2 << 12);
    assert!(!context.is_null());
    CGContextDrawImage(context, CGRect([0.0, 0.0, w as f64, h as f64]), image);
    CFRelease(context);
    CFRelease(image);
    pixels
}

fn compare(path: &Path, limit: usize) -> Result<usize, String> {
    let mut decoder = Decoder::new(File::open(path).unwrap()).map_err(|e| format!("{e:?}"))?;
    let (w, h) = (decoder.width, decoder.height);
    let mut canvas = Canvas::new(w, h);
    let bytes = path.as_os_str().as_bytes();
    unsafe {
        let null = std::ptr::null();
        let url = CFURLCreateFromFileSystemRepresentation(null, bytes.as_ptr(), bytes.len() as isize, 0);
        let source = CGImageSourceCreateWithURL(url, null);
        let count = CGImageSourceGetCount(source).min(limit);
        let mut result = Ok(count);
        for i in 0..count {
            if !matches!(decoder.advance(), Ok(true)) {
                result = Err(format!("ended at frame {i} of {count}"));
                break;
            }
            canvas.apply(&decoder.frame());
            let expected = reference(source, i, w, h);
            let ours = canvas.pixels();
            if let Some(at) = (0..w * h).find(|&p| ours[p] != expected[p]) {
                let different = (0..w * h).filter(|&p| ours[p] != expected[p]).count();
                result = Err(format!(
                    "frame {i}: {different} pixels differ, first at ({}, {}): {:08x}, expected {:08x}",
                    at % w, at / w, ours[at], expected[at]
                ));
                break;
            }
        }
        CFRelease(source);
        CFRelease(url);
        result
    }
}

#[test]
fn matches_imageio() {
    let dir = std::env::var_os("GIF_SAMPLES")
        .map(PathBuf::from)
        .unwrap_or_else(|| Path::new(env!("CARGO_MANIFEST_DIR")).join("../rgif/gifs"));
    let limit = std::env::var("GIF_FRAMES").map_or(300, |s| s.parse().unwrap());
    let Ok(entries) = std::fs::read_dir(&dir) else {
        eprintln!("skipped: {} not found", dir.display());
        return;
    };
    let failed = AtomicBool::new(false);
    std::thread::scope(|threads| {
        for path in entries.map(|e| e.unwrap().path()) {
            if path.extension().is_some_and(|e| e == "gif") {
                let failed = &failed;
                threads.spawn(move || {
                    let result = compare(&path, limit);
                    println!("{}: {result:?}", path.file_name().unwrap().to_string_lossy());
                    failed.fetch_or(result.is_err(), Ordering::Relaxed);
                });
            }
        }
    });
    assert!(!failed.into_inner());
}
