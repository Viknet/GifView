//! Compares composed frames with ffmpeg on real files.
//!
//! Reads every GIF in $GIF_SAMPLES (default ~/Pictures/GIFs/wikimedia) and
//! checks up to $GIF_FRAMES (default 100) frames of each. Skipped if there are
//! no files or no ffmpeg.
#![cfg(target_os = "linux")]

use gifview::canvas::Canvas;
use gifview::gif::Decoder;
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

fn compare(path: &Path, limit: usize) -> Result<usize, String> {
    let mut decoder = Decoder::new(File::open(path).unwrap()).map_err(|e| format!("{e:?}"))?;
    let (w, h) = (decoder.width, decoder.height);
    let mut canvas = Canvas::new(w, h);
    let mut ffmpeg = Command::new("ffmpeg")
        .args(["-v", "error", "-nostdin", "-ignore_loop", "1", "-i"])
        .arg(path)
        .args(["-fps_mode", "passthrough", "-frames:v", &limit.to_string()])
        .args(["-f", "rawvideo", "-pix_fmt", "bgra", "-"])
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut frames = ffmpeg.stdout.take().unwrap();
    let mut expected = vec![0u8; w * h * 4];
    let mut count = 0;
    let result = loop {
        if frames.read_exact(&mut expected).is_err() {
            break Ok(count);
        }
        if !matches!(decoder.advance(), Ok(true)) {
            break Err(format!("ended at frame {count}"));
        }
        canvas.apply(&decoder.frame());
        // The color of transparent pixels does not matter.
        let same = |ours: u32, theirs: [u8; 4]| {
            let theirs = u32::from_le_bytes(theirs);
            ours == theirs || (ours >> 24 == 0 && theirs >> 24 == 0)
        };
        let pixels = canvas.pixels().iter().zip(expected.as_chunks().0);
        let different = pixels.filter(|(o, t)| !same(**o, **t)).count();
        if different > 0 {
            break Err(format!("frame {count}: {different} pixels differ"));
        }
        count += 1;
    };
    let _ = ffmpeg.kill();
    let _ = ffmpeg.wait();
    match result {
        Ok(0) => Err("ffmpeg returned no frames".into()),
        other => other,
    }
}

#[test]
fn matches_ffmpeg() {
    let dir = std::env::var_os("GIF_SAMPLES").map(PathBuf::from).unwrap_or_else(|| {
        PathBuf::from(std::env::var_os("HOME").unwrap_or_default()).join("Pictures/GIFs/wikimedia")
    });
    let limit = std::env::var("GIF_FRAMES").map_or(100, |s| s.parse().unwrap());
    let Ok(entries) = std::fs::read_dir(&dir) else {
        eprintln!("skipped: {} not found", dir.display());
        return;
    };
    if Command::new("ffmpeg").arg("-version").stdout(Stdio::null()).status().is_err() {
        eprintln!("skipped: no ffmpeg");
        return;
    }
    let paths: Vec<_> = entries
        .map(|e| e.unwrap().path())
        .filter(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("gif")))
        .collect();
    let failed = std::thread::scope(|threads| {
        let checks: Vec<_> = paths
            .iter()
            .map(|path| {
                threads.spawn(move || {
                    let result = compare(path, limit);
                    println!("{}: {result:?}", path.file_name().unwrap().to_string_lossy());
                    result.is_err()
                })
            })
            .collect();
        checks.into_iter().map(|c| c.join().unwrap()).filter(|&failed| failed).count()
    });
    assert_eq!(failed, 0, "files that differ");
}
