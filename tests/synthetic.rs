use gifview::canvas::{interlaced_row, Canvas};
use gifview::gif::Decoder;
use gifview::player::{Player, Step};

const R: u32 = 0xffff_0000;
const G: u32 = 0xff00_ff00;
const B: u32 = 0xff00_00ff;
const W: u32 = 0xffff_ffff;
const BLACK: u32 = 0xff00_0000;

/// Builds a GIF whose global palette is red, green, blue, white.
struct Builder(Vec<u8>);

struct Image<'a> {
    rect: [u16; 4],
    pixels: &'a [u8],
    disposal: u8,
    transparent: Option<u8>,
    interlaced: bool,
    local: Option<[u8; 6]>,
    delay: u16,
}

impl Default for Image<'_> {
    fn default() -> Self {
        Image {
            rect: [0, 0, 2, 2],
            pixels: &[],
            disposal: 1,
            transparent: None,
            interlaced: false,
            local: None,
            delay: 5,
        }
    }
}

/// Packs 3-bit codes.
fn pack(codes: impl IntoIterator<Item = u8>) -> Vec<u8> {
    let (mut acc, mut n, mut out) = (0u32, 0, vec![]);
    for c in codes {
        acc |= (c as u32) << n;
        n += 3;
        if n >= 8 {
            out.push(acc as u8);
            acc >>= 8;
            n -= 8;
        }
    }
    out.push(acc as u8);
    out
}

impl Builder {
    fn new(w: u16, h: u16) -> Self {
        let mut v = b"GIF89a".to_vec();
        v.extend(w.to_le_bytes());
        v.extend(h.to_le_bytes());
        v.extend([0x81, 0, 0]);
        v.extend([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255]);
        Builder(v)
    }

    fn image_raw(mut self, i: Image, lzw: &[u8]) -> Self {
        let v = &mut self.0;
        let flags = i.disposal << 2 | i.transparent.is_some() as u8;
        v.extend([0x21, 0xf9, 4, flags]);
        v.extend(i.delay.to_le_bytes());
        v.extend([i.transparent.unwrap_or(0), 0, 0x2c]);
        i.rect.iter().for_each(|x| v.extend(x.to_le_bytes()));
        v.push((i.local.is_some() as u8) << 7 | (i.interlaced as u8) << 6);
        v.extend(i.local.iter().flatten());
        v.extend([2, lzw.len() as u8]);
        v.extend(lzw);
        v.push(0);
        self
    }

    /// Uncompressed: a clear code before every pixel keeps codes at 3 bits.
    fn image(self, i: Image) -> Self {
        let data = pack(i.pixels.iter().flat_map(|&p| [4, p]).chain([5]));
        self.image_raw(i, &data)
    }

    fn end(mut self) -> Vec<u8> {
        self.0.push(0x3b);
        self.0
    }
}

fn compose(gif: &[u8]) -> Vec<Vec<u32>> {
    let mut d = Decoder::new(gif).unwrap();
    let mut c = Canvas::new(d.width, d.height);
    let mut out = vec![];
    while let Ok(true) = d.advance() {
        c.apply(&d.frame());
        out.push(c.pixels().to_vec());
    }
    out
}

#[test]
fn disposal_applies_after_its_own_frame() {
    let last_two = |disposal| {
        compose(
            &Builder::new(2, 2)
                .image(Image { pixels: &[0; 4], ..Default::default() })
                .image(Image { rect: [0, 0, 2, 1], pixels: &[1, 1], disposal, ..Default::default() })
                .image(Image { rect: [1, 1, 1, 1], pixels: &[2], ..Default::default() })
                .end(),
        )[1..]
            .to_vec()
    };
    assert_eq!(last_two(1), [[G, G, R, R], [G, G, R, B]]);
    assert_eq!(last_two(2), [[G, G, R, R], [0, 0, R, B]]);
    assert_eq!(last_two(3), [[G, G, R, R], [R, R, R, B]]);
}

#[test]
fn transparency_shows_what_is_below() {
    let gif = Builder::new(2, 2)
        .image(Image { pixels: &[0, 1, 0, 1], transparent: Some(1), ..Default::default() })
        .image(Image { pixels: &[3, 2, 2, 3], transparent: Some(3), ..Default::default() })
        .end();
    assert_eq!(compose(&gif), [[R, 0, R, 0], [R, B, B, 0]]);
}

#[test]
fn local_palette_applies_to_one_frame() {
    let local = Some([0, 0, 255, 255, 255, 255]);
    let gif = Builder::new(2, 2)
        .image(Image { pixels: &[0, 1, 2, 0], local, ..Default::default() })
        .image(Image { pixels: &[0, 0, 1, 1], ..Default::default() })
        .end();
    // Index 2 is outside the local palette.
    assert_eq!(compose(&gif), [[B, W, BLACK, B], [R, R, G, G]]);
}

#[test]
fn interlaced_rows_cover_every_line_once() {
    let order: Vec<_> = (0..10).map(|i| interlaced_row(i, 10)).collect();
    assert_eq!(order, [0, 8, 4, 2, 6, 1, 3, 5, 7, 9]);
    for h in 1..70 {
        let mut rows: Vec<_> = (0..h).map(|i| interlaced_row(i, h)).collect();
        rows.sort();
        assert!(rows.into_iter().eq(0..h));
    }
    // Stored order for five rows is 0, 4, 2, 1, 3.
    let gif = Builder::new(1, 5)
        .image(Image { rect: [0, 0, 1, 5], pixels: &[0, 1, 2, 3, 0], interlaced: true, ..Default::default() })
        .end();
    assert_eq!(compose(&gif), [[R, W, B, R, G]]);
}

#[test]
fn frames_are_clipped_to_the_canvas() {
    let gif = Builder::new(2, 2)
        .image(Image { rect: [1, 1, 2, 2], pixels: &[1, 2, 2, 2], disposal: 3, ..Default::default() })
        .image(Image { rect: [9, 9, 2, 2], pixels: &[1; 4], disposal: 2, ..Default::default() })
        .image(Image { rect: [0, 0, 0, 0], ..Default::default() })
        .end();
    assert_eq!(compose(&gif), [[0, 0, 0, G], [0; 4], [0; 4]]);
}

#[test]
fn self_referencing_codes() {
    // 6 is "00" and 7 is "000"; each is used while it is being defined.
    let i = Image { rect: [0, 0, 2, 3], ..Default::default() };
    let gif = Builder::new(2, 3).image_raw(i, &pack([4, 0, 6, 7])).end();
    assert_eq!(compose(&gif), [[R; 6]]);
}

#[test]
fn bad_codes_and_short_or_long_data() {
    // Code 7 does not exist straight after a clear.
    let bad = Builder::new(2, 2).image_raw(Image::default(), &pack([4, 7])).end();
    assert!(compose(&bad).is_empty());
    let short = Builder::new(2, 2).image(Image { pixels: &[1], ..Default::default() }).end();
    assert_eq!(compose(&short), [[G, 0, 0, 0]]);
    let long = Builder::new(2, 2).image(Image { pixels: &[1; 9], ..Default::default() }).end();
    assert_eq!(compose(&long), [[G; 4]]);
}

#[test]
fn delays_follow_browser_rules() {
    for (delay, ms) in [(0, 100), (1, 100), (2, 20), (50, 500)] {
        let gif = Builder::new(2, 2).image(Image { pixels: &[0; 4], delay, ..Default::default() }).end();
        let mut d = Decoder::new(&gif[..]).unwrap();
        assert!(d.advance().unwrap());
        assert_eq!(d.frame().info.delay_ms, ms);
    }
}

#[test]
fn player_loops_stops_and_fails() {
    let frame = || Image { pixels: &[0; 4], ..Default::default() };
    let still = Builder::new(2, 2).image(frame()).end();
    let mut p = Player::new(&still[..]).unwrap();
    assert_eq!(p.advance().unwrap(), Step::Frame { first: true });
    assert_eq!(p.advance().unwrap(), Step::Still);
    assert_eq!(p.advance().unwrap(), Step::Still);

    // Damage after two frames: loop over the good ones.
    let mut two = Builder::new(2, 2).image(frame()).image(frame()).0;
    two.extend([0x2c, 1, 2]);
    let mut p = Player::new(&two[..]).unwrap();
    for i in 0..10 {
        assert_eq!(p.advance().unwrap(), Step::Frame { first: i % 2 == 0 });
    }

    let empty = Builder::new(2, 2).end();
    assert!(Player::new(&empty[..]).unwrap().advance().is_err());
}

/// Plays up to 8 frames; only a panic is a failure.
fn play(data: &[u8]) {
    let Ok(mut p) = Player::new(data) else { return };
    let (w, h) = (p.decoder.width, p.decoder.height);
    if w * h > 1 << 20 {
        return;
    }
    let mut c = Canvas::new(w, h);
    for _ in 0..8 {
        match p.advance() {
            Ok(Step::Frame { .. }) => c.apply(&p.decoder.frame()),
            _ => break,
        }
    }
}

#[test]
fn damaged_files_never_panic() {
    let gif = Builder::new(3, 3)
        .image(Image { rect: [0, 0, 3, 3], pixels: &[0, 1, 2, 3, 0, 1, 2, 3, 0], disposal: 3, ..Default::default() })
        .image(Image { rect: [1, 1, 2, 2], pixels: &[1, 2, 3, 0], disposal: 2, interlaced: true, local: Some([9; 6]), ..Default::default() })
        .image_raw(Image { rect: [0, 0, 3, 2], ..Default::default() }, &pack([4, 0, 6, 7]))
        .end();
    assert_eq!(compose(&gif).len(), 3);
    for n in 0..gif.len() {
        play(&gif[..n]);
    }
    for i in 0..gif.len() {
        for value in 0..=255 {
            let mut bad = gif.clone();
            bad[i] = value;
            play(&bad);
        }
    }
}
