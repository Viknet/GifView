//! C interface; see include/gifview.h for the contract.

use crate::canvas::Canvas;
use crate::gif::Error;
use crate::player::{Player, Step};
use std::ffi::{c_char, c_int, c_void, CStr, OsStr};
use std::fs::File;
use std::os::unix::ffi::OsStrExt;

pub struct Gif {
    player: Player<File>,
    canvas: Canvas,
    /// The ready frame starts a pass over the file.
    first: bool,
    /// At least one frame was returned.
    started: bool,
}

fn open(path: &CStr) -> Result<Gif, Error> {
    let file = File::open(OsStr::from_bytes(path.to_bytes())).map_err(Error::Io)?;
    let player = Player::new(file)?;
    Ok(Gif {
        canvas: Canvas::new(player.decoder.width, player.decoder.height),
        player,
        first: true,
        started: false,
    })
}

/// # Safety
/// `path` is a C string; `error` is null or has room for `error_size` bytes.
#[no_mangle]
pub unsafe extern "C" fn gv_open(
    path: *const c_char,
    error: *mut c_char,
    error_size: usize,
) -> *mut Gif {
    match open(CStr::from_ptr(path)) {
        Ok(gif) => Box::into_raw(Box::new(gif)),
        Err(e) => {
            if !error.is_null() && error_size > 0 {
                let text = match e {
                    Error::Io(e) => e.to_string(),
                    Error::Truncated => "file is truncated".into(),
                    Error::Corrupt(s) | Error::Unsupported(s) => s.into(),
                };
                let n = text.len().min(error_size - 1);
                std::ptr::copy_nonoverlapping(text.as_ptr(), error.cast(), n);
                *error.add(n) = 0;
            }
            std::ptr::null_mut()
        }
    }
}

/// # Safety
/// `gif` came from `gv_open` and is not used again.
#[no_mangle]
pub unsafe extern "C" fn gv_close(gif: *mut Gif) {
    if !gif.is_null() {
        drop(Box::from_raw(gif));
    }
}

/// # Safety
/// All pointers are valid.
#[no_mangle]
pub unsafe extern "C" fn gv_size(gif: *const Gif, width: *mut u32, height: *mut u32) {
    let decoder = &(*gif).player.decoder;
    *width = decoder.width as u32;
    *height = decoder.height as u32;
}

/// # Safety
/// All pointers are valid and `gif` is not in use elsewhere.
#[no_mangle]
pub unsafe extern "C" fn gv_advance(gif: *mut Gif, delay_ms: *mut u32) -> c_int {
    let gif = &mut *gif;
    match gif.player.advance() {
        Ok(Step::Frame { first }) => {
            gif.first = first;
            *delay_ms = gif.player.decoder.frame().info.delay_ms;
            let looped = first && gif.started;
            gif.started = true;
            looped as c_int
        }
        Ok(Step::Still) => 2,
        Err(_) => -1,
    }
}

/// # Safety
/// `pixels` has room for `stride` bytes per canvas row, is 4-byte aligned,
/// and `stride` is a multiple of 4 no smaller than a row.
#[no_mangle]
pub unsafe extern "C" fn gv_compose(gif: *mut Gif, pixels: *mut c_void, stride: usize) {
    let gif = &mut *gif;
    let width = gif.player.decoder.width;
    let canvas = &mut gif.canvas;
    if gif.first {
        canvas.reset();
    }
    canvas.apply(&gif.player.decoder.frame());
    for (y, row) in canvas.pixels().chunks_exact(width).enumerate() {
        let dst = pixels.cast::<u8>().add(y * stride).cast::<u32>();
        std::ptr::copy_nonoverlapping(row.as_ptr(), dst, width);
    }
}
