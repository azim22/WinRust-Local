//! Native translucent dock: Windows blends the cached premultiplied foreground against the
//! current desktop every composition frame. There is no capture, CPU readback or refraction.
use super::*;
use super::capture::{CACHE, cut, flat};
use super::fade::Key;

pub(crate) fn dock_live() -> bool {
    let cfg = winrust_common::style::glass_cfg();
    crate::style().glass() && cfg.liquid && cfg.live_dock
}

/// Keep even the clearest glass hit-testable and legible; tint 100 is opaque.
pub(super) fn opacity(tint: u8) -> u8 {
    (46 + 209 * u32::from(tint.min(100)) / 100) as u8
}

/// Scale every premultiplied BGRA channel, including the existing alpha.
pub(crate) fn scale_alpha(p: u32, a: u8) -> u32 {
    let k = |shift: u32| ((p >> shift & 255) * u32::from(a) / 255) << shift;
    k(24) | k(16) | k(8) | k(0)
}

/// A translucent highlight over a premultiplied pixel (RGB is straight source colour).
pub(super) fn source_over(dst: u32, src: [u8; 3], a: f32) -> u32 {
    let a = (a.clamp(0.0, 1.0) * 255.0) as u32;
    let ia = 255 - a;
    let alpha = a + (dst >> 24) * ia / 255;
    let c = |n: usize, shift: u32| (u32::from(src[n]) * a + ((dst >> shift) & 255) * ia) / 255;
    alpha << 24 | c(0, 16).min(alpha) << 16 | c(1, 8).min(alpha) << 8 | c(2, 0).min(alpha)
}

/// GDI can zero alpha when it draws an opaque primitive or write straight RGB.
/// Retain valid premultiplied pixels; only repair invalid writes in the solid span.
/// Corners are copied separately, so alpha zero here is a GDI draw, not a hole.
pub(super) fn finish_span(px: &mut [u32], native: bool) {
    for p in px {
        let a = *p >> 24;
        if !native || a == 0 || [16, 8, 0].iter().any(|&s| (*p >> s & 255) > a) {
            *p |= 0xFF00_0000;
        }
    }
}

pub(super) fn base(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool) {
    let alpha = opacity(tint);
    let key = Key { w, h, radius, mat: Mat::Bar as u8, tint, light, native_alpha: alpha, ..Key::default() };
    CACHE.with_borrow_mut(|c| {
        let id = hwnd as isize;
        if !c.contains_key(&id) {
            c.retain(|&k, _| unsafe { IsWindow(k as HWND) != 0 });
        }
        let e = c.entry(id).or_default();
        if e.key != key || e.baked.len() != frame.len() {
            e.cap_px = Vec::new();
            e.look = None;
            e.asked = None;
            e.was.clear();
            e.fade = None;
            e.stale = false;
            // A single small foreground buffer. Recalculating it is driven by geometry
            // or appearance, never by desktop movement.
            let mut bg = vec![0xFF00_0000 | flat(Mat::Bar, light); frame.len()];
            e.spans = cut(&mut bg, w, h, radius);
            bg.iter_mut().for_each(|p| *p = scale_alpha(*p, alpha));
            e.baked = bg;
            e.key = key;
        }
        e.live = live;
        frame.copy_from_slice(&e.baked);
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn opacity_is_clickable_monotonic_and_bounded() {
        assert_eq!((opacity(0), opacity(100), opacity(255)), (46, 255, 255));
        assert!((0..100).all(|n| opacity(n) <= opacity(n+1)));
    }

    #[test]
    fn live_background_does_not_contain_desktop_pixels() {
        let mut frame = [0; 60];
        {
            let h = 99 as HWND;
            base(h, &mut frame, 10, 6, 2, 35, false, true);
            let saved = frame;
            refresh(h);
            base(h, &mut frame, 10, 6, 2, 35, false, true);
            assert_eq!(frame, saved);
            assert_eq!(frame[34] >> 24, u32::from(opacity(35)));
            CACHE.with_borrow(|c| {
                let e = c.get(&(h as isize)).unwrap();
                assert!(e.cap_px.is_empty() && e.look.is_none() && e.asked.is_none() && !e.stale && !e.key.gpu);
            });
        }
    }

    #[test]
    fn alpha_invariants_preserved_for_tint_highlight_and_edges() {
        for a in 0..=255u8 {
            let p = scale_alpha(0xFFAC4E2A, a);
            assert_eq!(p >> 24, u32::from(a));
            for &f in &[0.0, 0.1, 0.5, 1.0] {
                let q = source_over(p, [255, 180, 9], f);
                let alpha = q >> 24;
                assert!([0,8,16].iter().all(|&s| (q >> s & 255) <= alpha));
            }
            assert_eq!(scale_alpha(p, 0), 0);
        }
        assert_eq!(source_over(0, [255, 0, 0], 0.5), 0x7F7F0000);
        assert_eq!(source_over(0, [255, 0, 0], 1.0), 0xFFFF0000);
    }

    #[test]
    fn gdi_repair_does_not_make_the_tint_or_antialiased_icons_opaque() {
        let mut px = [0x76402010, 0x00000000, 0x00224466, 0x1011FF11, 0x80665544];
        finish_span(&mut px, true);
        assert_eq!(px, [0x76402010, 0xFF000000, 0xFF224466, 0xFF11FF11, 0x80665544]);
        finish_span(&mut px, false);
        assert_eq!(px[0] >> 24, 255);
    }

    #[test]
    fn same_translucent_foreground_composites_over_moving_desktop_without_a_new_frame() {
        let fg = scale_alpha(0xFF282828, opacity(35));
        let a = fg >> 24;
        let blend = |bg: u32| (fg & 255) + bg * (255 - a) / 255;
        assert!(blend(255) > blend(0) + 100);
        assert_eq!(blend(255) - blend(0),255-a);
    }
}
