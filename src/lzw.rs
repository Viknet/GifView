//! Incremental GIF LZW decoder.
//!
//! Every dictionary string is a string that was already written to the output
//! plus the byte that followed it, so an entry is just (offset, length) into
//! the output buffer and expanding a code is a forward copy.

const MAX_CODES: usize = 4096;

#[derive(Debug, PartialEq, Eq)]
pub struct BadCode;

#[derive(Clone, Copy, Default)]
struct Entry {
    offset: u32,
    len: u32,
}

pub struct Lzw {
    table: Box<[Entry; MAX_CODES]>,
    bits: u64,
    nbits: u32,
    clear: u16,
    next: u16,
    size: u32,
    min_size: u32,
    /// The previous string; its length is 0 right after a clear code.
    prev: Entry,
    written: usize,
    done: bool,
}

impl Default for Lzw {
    fn default() -> Self {
        Lzw {
            table: Box::new([Entry::default(); MAX_CODES]),
            bits: 0,
            nbits: 0,
            clear: 0,
            next: 0,
            size: 0,
            min_size: 0,
            prev: Entry::default(),
            written: 0,
            done: true,
        }
    }
}

impl Lzw {
    pub fn start(&mut self, min_code_size: u8) -> Result<(), BadCode> {
        // Also makes `written` safe to use if this frame is rejected.
        self.written = 0;
        self.done = true;
        if !(1..=8).contains(&min_code_size) {
            return Err(BadCode);
        }
        self.min_size = min_code_size as u32;
        self.clear = 1 << min_code_size;
        self.reset_table();
        self.bits = 0;
        self.nbits = 0;
        self.done = false;
        Ok(())
    }

    fn reset_table(&mut self) {
        self.next = self.clear + 2;
        self.size = self.min_size + 1;
        self.prev.len = 0;
    }

    /// Number of output bytes that hold decoded data.
    pub fn written(&self) -> usize {
        self.written
    }

    /// Decodes one chunk of input. `out` must be the same buffer for every
    /// call since `start`. Input after the end code or a full buffer is ignored.
    pub fn feed(&mut self, data: &[u8], out: &mut [u8]) -> Result<(), BadCode> {
        let mut pos = 0;
        while !self.done {
            while self.nbits <= 56 && pos < data.len() {
                self.bits |= (data[pos] as u64) << self.nbits;
                self.nbits += 8;
                pos += 1;
            }
            if self.nbits < self.size {
                break;
            }
            while self.nbits >= self.size && !self.done {
                let code = (self.bits & ((1 << self.size) - 1)) as u16;
                self.bits >>= self.size;
                self.nbits -= self.size;
                self.code(code, out)?;
            }
        }
        Ok(())
    }

    #[inline(always)]
    fn code(&mut self, code: u16, out: &mut [u8]) -> Result<(), BadCode> {
        if code == self.clear {
            self.reset_table();
            return Ok(());
        }
        let dst = self.written;
        let room = out.len() - dst;
        if code == self.clear + 1 || room == 0 {
            self.done = true;
            return Ok(());
        }
        // The new entry is the previous string plus the byte written next, so
        // it can be added first. That also covers code == next.
        if self.prev.len != 0 && (self.next as usize) < MAX_CODES {
            self.table[self.next as usize] = Entry {
                offset: self.prev.offset,
                len: self.prev.len + 1,
            };
            self.next += 1;
            if self.next == 1 << self.size && self.size < 12 {
                self.size += 1;
            }
        }

        let len;
        if code < self.clear {
            out[dst] = code as u8;
            len = 1;
        } else {
            if code >= self.next || self.prev.len == 0 {
                return Err(BadCode);
            }
            let e = self.table[code as usize];
            let src = e.offset as usize;
            len = (e.len as usize).min(room);
            if src + len > dst {
                // Overlap: the string ends with its own first byte.
                for i in 0..len {
                    out[dst + i] = out[src + i];
                }
            } else if len <= 16 && room >= 16 {
                // Bytes past `len` are overwritten by the next code.
                let chunk: [u8; 16] = out[src..src + 16].try_into().unwrap();
                out[dst..dst + 16].copy_from_slice(&chunk);
            } else {
                out.copy_within(src..src + len, dst);
            }
        }
        self.prev = Entry {
            offset: dst as u32,
            len: len as u32,
        };
        self.written = dst + len;
        Ok(())
    }
}
