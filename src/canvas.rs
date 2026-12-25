//! Composes frames into a premultiplied BGRA canvas.

use crate::gif::{Disposal, Frame, Rect};

pub struct Canvas {
    width: usize,
    height: usize,
    pixels: Vec<u32>,
    /// What to undo before the next frame: the clipped area and how.
    pending: (Rect, Disposal),
    /// Pixels under the last "restore previous" frame.
    backup: Vec<u32>,
}

impl Canvas {
    pub fn new(width: usize, height: usize) -> Self {
        Canvas {
            width,
            height,
            pixels: vec![0; width * height],
            pending: Default::default(),
            backup: Vec::new(),
        }
    }

    pub fn pixels(&self) -> &[u32] {
        &self.pixels
    }

    pub fn reset(&mut self) {
        self.pixels.fill(0);
        self.pending = Default::default();
    }

    fn clip(&self, r: Rect) -> Rect {
        let left = r.left.min(self.width);
        let top = r.top.min(self.height);
        Rect {
            left,
            top,
            width: r.width.min(self.width - left),
            height: r.height.min(self.height - top),
        }
    }

    fn row(&mut self, r: Rect, y: usize) -> &mut [u32] {
        let start = (r.top + y) * self.width + r.left;
        &mut self.pixels[start..start + r.width]
    }

    fn dispose(&mut self) {
        let (area, disposal) = std::mem::take(&mut self.pending);
        match disposal {
            Disposal::Keep => {}
            Disposal::Clear => (0..area.height).for_each(|y| self.row(area, y).fill(0)),
            Disposal::Previous => {
                let backup = std::mem::take(&mut self.backup);
                for y in 0..area.height {
                    let old = &backup[y * area.width..][..area.width];
                    self.row(area, y).copy_from_slice(old);
                }
                self.backup = backup;
            }
        }
    }

    pub fn apply(&mut self, frame: &Frame) {
        self.dispose();
        let info = &frame.info;
        let area = self.clip(info.rect);
        self.pending = (area, info.disposal);
        if info.disposal == Disposal::Previous {
            let mut backup = std::mem::take(&mut self.backup);
            backup.clear();
            (0..area.height).for_each(|y| backup.extend_from_slice(self.row(area, y)));
            self.backup = backup;
        }
        if area.width == 0 || area.height == 0 {
            return;
        }

        for (i, src) in frame.indices.chunks(info.rect.width).enumerate() {
            let y = if info.interlaced {
                interlaced_row(i, info.rect.height)
            } else {
                i
            };
            if y >= area.height {
                continue;
            }
            let pixels = self.row(area, y).iter_mut().zip(src);
            match info.transparent {
                None => pixels.for_each(|(d, &s)| *d = frame.palette[s as usize]),
                Some(t) => pixels.for_each(|(d, &s)| {
                    let color = frame.palette[s as usize];
                    *d = if s == t { *d } else { color };
                }),
            }
        }
    }
}

/// Maps the i-th stored row of an interlaced frame to its position.
pub fn interlaced_row(mut i: usize, height: usize) -> usize {
    for (start, step) in [(0, 8), (4, 8), (2, 4), (1, 2)] {
        let rows = height.saturating_sub(start).div_ceil(step);
        if i < rows {
            return start + i * step;
        }
        i -= rows;
    }
    height
}
