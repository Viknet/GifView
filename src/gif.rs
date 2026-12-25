//! Streaming GIF parser. Holds one read window and one decoded frame.

use crate::lzw::Lzw;
use std::fs::File;
use std::io;
use std::os::unix::fs::FileExt;

/// Largest accepted canvas side; also the usual GPU texture limit.
pub const MAX_SIDE: usize = 16384;
const WINDOW: usize = 256 * 1024;
const OPAQUE_BLACK: u32 = 0xff00_0000;

/// Colors as 0xAARRGGBB, which is BGRA in little-endian memory. Always 256
/// entries, so any index is valid.
pub type Palette = [u32; 256];

#[derive(Debug)]
pub enum Error {
    Io(io::Error),
    Truncated,
    Corrupt(&'static str),
    Unsupported(&'static str),
}

pub trait ReadAt {
    fn read_at(&self, buf: &mut [u8], offset: u64) -> io::Result<usize>;
}

impl ReadAt for File {
    fn read_at(&self, buf: &mut [u8], offset: u64) -> io::Result<usize> {
        FileExt::read_at(self, buf, offset)
    }
}

impl ReadAt for &[u8] {
    fn read_at(&self, buf: &mut [u8], offset: u64) -> io::Result<usize> {
        let rest = &self[(offset as usize).min(self.len())..];
        let n = rest.len().min(buf.len());
        buf[..n].copy_from_slice(&rest[..n]);
        Ok(n)
    }
}

/// Sliding window over the file.
struct Reader<S> {
    source: S,
    buf: Box<[u8]>,
    start: usize,
    end: usize,
    /// File offset of `buf[end]`.
    offset: u64,
}

impl<S: ReadAt> Reader<S> {
    fn new(source: S) -> Self {
        Reader {
            source,
            buf: vec![0; WINDOW].into_boxed_slice(),
            start: 0,
            end: 0,
            offset: 0,
        }
    }

    fn position(&self) -> u64 {
        self.offset - (self.end - self.start) as u64
    }

    fn seek(&mut self, position: u64) {
        self.start = 0;
        self.end = 0;
        self.offset = position;
    }

    /// Returns the next `n` bytes; `n` must be far smaller than the window.
    #[inline]
    fn take(&mut self, n: usize) -> Result<&[u8], Error> {
        if self.end - self.start < n {
            self.refill(n)?;
        }
        self.start += n;
        Ok(&self.buf[self.start - n..self.start])
    }

    #[cold]
    fn refill(&mut self, n: usize) -> Result<(), Error> {
        self.buf.copy_within(self.start..self.end, 0);
        self.end -= self.start;
        self.start = 0;
        while self.end < n {
            match self.source.read_at(&mut self.buf[self.end..], self.offset) {
                Ok(0) => return Err(Error::Truncated),
                Ok(got) => {
                    self.end += got;
                    self.offset += got as u64;
                }
                Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                Err(e) => return Err(Error::Io(e)),
            }
        }
        Ok(())
    }

    fn byte(&mut self) -> Result<u8, Error> {
        Ok(self.take(1)?[0])
    }

    fn palette(&mut self, flags: u8, palette: &mut Palette) -> Result<(), Error> {
        palette.fill(OPAQUE_BLACK);
        let bytes = self.take(3 * (2 << (flags & 7)))?;
        for (color, c) in palette.iter_mut().zip(bytes.chunks_exact(3)) {
            *color = u32::from_be_bytes([0xff, c[0], c[1], c[2]]);
        }
        Ok(())
    }

    fn skip_sub_blocks(&mut self) -> Result<(), Error> {
        loop {
            let n = self.byte()? as usize;
            if n == 0 {
                return Ok(());
            }
            self.take(n)?;
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Disposal {
    #[default]
    Keep,
    Clear,
    Previous,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Rect {
    pub left: usize,
    pub top: usize,
    pub width: usize,
    pub height: usize,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct FrameInfo {
    pub rect: Rect,
    pub interlaced: bool,
    pub local_palette: bool,
    pub disposal: Disposal,
    pub transparent: Option<u8>,
    pub delay_ms: u32,
}

/// One decoded frame. `indices` can be shorter than the rectangle if the file
/// supplied too few pixels.
pub struct Frame<'a> {
    pub info: FrameInfo,
    pub palette: &'a Palette,
    pub indices: &'a [u8],
}

pub struct Decoder<S> {
    reader: Reader<S>,
    pub width: usize,
    pub height: usize,
    global: Box<Palette>,
    local: Box<Palette>,
    first_block: u64,
    lzw: Lzw,
    indices: Vec<u8>,
    info: FrameInfo,
}

fn u16_at(b: &[u8], i: usize) -> usize {
    u16::from_le_bytes([b[i], b[i + 1]]) as usize
}

impl<S: ReadAt> Decoder<S> {
    pub fn new(source: S) -> Result<Self, Error> {
        let mut reader = Reader::new(source);
        let h = reader.take(13)?;
        if &h[..3] != b"GIF" {
            return Err(Error::Unsupported("not a GIF file"));
        }
        let (width, height, flags) = (u16_at(h, 6), u16_at(h, 8), h[10]);
        if width == 0 || height == 0 {
            return Err(Error::Unsupported("image has no area"));
        }
        if width > MAX_SIDE || height > MAX_SIDE {
            return Err(Error::Unsupported("image is too large"));
        }
        let mut global = Box::new([OPAQUE_BLACK; 256]);
        if flags & 0x80 != 0 {
            reader.palette(flags, &mut global)?;
        }
        Ok(Decoder {
            first_block: reader.position(),
            reader,
            width,
            height,
            global,
            local: Box::new([OPAQUE_BLACK; 256]),
            lzw: Lzw::default(),
            indices: Vec::new(),
            info: FrameInfo::default(),
        })
    }

    pub fn rewind(&mut self) {
        self.reader.seek(self.first_block);
    }

    /// The frame decoded by the last successful `advance`.
    pub fn frame(&self) -> Frame<'_> {
        Frame {
            info: self.info,
            palette: if self.info.local_palette {
                &self.local
            } else {
                &self.global
            },
            indices: &self.indices[..self.lzw.written()],
        }
    }

    /// Decodes the next frame. Returns false at the end of the file.
    pub fn advance(&mut self) -> Result<bool, Error> {
        self.info = FrameInfo {
            delay_ms: 100,
            ..Default::default()
        };
        loop {
            match self.reader.byte()? {
                0x2c => return self.image().map(|()| true),
                0x21 => {
                    let label = self.reader.byte()?;
                    if label == 0xf9 {
                        self.control()?;
                    } else {
                        self.reader.skip_sub_blocks()?;
                    }
                }
                0x3b => return Ok(false),
                0x00 => {} // Stray terminators are common and harmless.
                _ => return Err(Error::Corrupt("unknown block")),
            }
        }
    }

    fn control(&mut self) -> Result<(), Error> {
        let n = self.reader.byte()? as usize;
        if n == 0 {
            return Ok(());
        }
        let b = self.reader.take(n)?;
        if n >= 4 {
            self.info.disposal = match (b[0] >> 2) & 7 {
                2 => Disposal::Clear,
                3 => Disposal::Previous,
                _ => Disposal::Keep,
            };
            self.info.transparent = (b[0] & 1 != 0).then_some(b[3]);
            // Same rule as browsers: 0 and 1 mean "unspecified".
            self.info.delay_ms = match u16_at(b, 1) {
                0 | 1 => 100,
                cs => cs as u32 * 10,
            };
        }
        self.reader.skip_sub_blocks()
    }

    fn image(&mut self) -> Result<(), Error> {
        let b = self.reader.take(9)?;
        let rect = Rect {
            left: u16_at(b, 0),
            top: u16_at(b, 2),
            width: u16_at(b, 4),
            height: u16_at(b, 6),
        };
        let flags = b[8];
        self.info.rect = rect;
        self.info.interlaced = flags & 0x40 != 0;
        self.info.local_palette = flags & 0x80 != 0;
        if self.info.local_palette {
            self.reader.palette(flags, &mut self.local)?;
        }

        let area = rect.width * rect.height;
        if area > MAX_SIDE * MAX_SIDE {
            return Err(Error::Unsupported("frame is too large"));
        }
        let bad = |_| Error::Corrupt("bad LZW data");
        self.lzw.start(self.reader.byte()?).map_err(bad)?;
        if self.indices.len() < area {
            // Fresh zeroed memory is mapped lazily, unlike resize().
            self.indices = vec![0; area];
        }
        let out = &mut self.indices[..area];
        loop {
            let n = self.reader.byte()? as usize;
            if n == 0 {
                return Ok(());
            }
            self.lzw.feed(self.reader.take(n)?, out).map_err(bad)?;
        }
    }
}
