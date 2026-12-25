//! Endless playback: loops the file and stops for still images.

use crate::gif::{Decoder, Error, ReadAt};

pub struct Player<S> {
    pub decoder: Decoder<S>,
    /// Good frames seen in this pass over the file.
    frames: usize,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Step {
    /// `decoder.frame()` is ready. `first` marks the start of a pass, when
    /// the canvas must be reset.
    Frame { first: bool },
    /// The only frame in the file was already returned.
    Still,
}

impl<S: ReadAt> Player<S> {
    pub fn new(source: S) -> Result<Self, Error> {
        Ok(Player {
            decoder: Decoder::new(source)?,
            frames: 0,
        })
    }

    pub fn advance(&mut self) -> Result<Step, Error> {
        // Damage after at least one good frame counts as the end of the file.
        let end = match self.decoder.advance() {
            Ok(true) => None,
            Ok(false) => Some(Error::Corrupt("no images in file")),
            Err(e) => Some(e),
        };
        if let Some(error) = end {
            match self.frames {
                0 => return Err(error),
                1 => return Ok(Step::Still),
                _ => {}
            }
            self.frames = 0;
            self.decoder.rewind();
            if !self.decoder.advance()? {
                return Err(error);
            }
        }
        self.frames += 1;
        Ok(Step::Frame {
            first: self.frames == 1,
        })
    }
}
