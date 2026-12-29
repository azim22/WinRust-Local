//! Native translucent dock: Windows blends the cached premultiplied foreground against the
//! current desktop every composition frame. The optional native backdrop adds real blur;
//! a cached directional glass rim supplies the edge highlights without sampling pixels.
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

/// Signed distance to the rounded outline; the near-edge specular band is
/// calculated only when the foreground buffer changes size, tint or theme.
fn rim_distance(x: i32, y: i32, w: i32, h: i32, radius: i32) -> f32 {
    let r = radius.clamp(0, w.min(h) / 2) as f32;
    let qx = (x as f32 + 0.5 - w as f32 * 0.5).abs() - (w as f32 * 0.5 - r);
    let qy = (y as f32 + 0.5 - h as f32 * 0.5).abs() - (h as f32 * 0.5 - r);
    r - (qx.max(0.0).hypot(qy.max(0.0)) + qx.max(qy).min(0.0))
}

fn bevel(pixels: &mut [u32], spans: &[(i32,i32)], w: i32, h: i32, r: i32, light: bool) {
    let band = (h as f32 * 0.065).clamp(1.5, 4.0);
    for (y, &(a,b)) in spans.iter().enumerate() {
        for x in a..b {
            let depth = rim_distance(x,y as i32,w,h,r);
            if depth > band || depth < 0.0 { continue }
            let p = &mut pixels[y*w as usize+x as usize];
            let top = 1.0 - y as f32 / h.max(1) as f32;
            let falloff = (1.0 - depth / band).clamp(0.0, 1.0);
            // Narrow directional reflection and a darker lower lip. The background is
            // still live underneath; this is a specular contour, not optical refraction.
            *p = source_over(*p, [255,255,255], falloff * (0.10 + 0.46 * top));
            *p = source_over(*p, [0,0,0], falloff * (1.0-top) * if light {0.28} else {0.15});
        }
    }
}

#[cfg(test)]
pub(super) fn base(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool) {
    base_with_glass(hwnd,frame,w,h,radius,tint,light,live,false)
}

pub(super) fn base_with_glass(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool, compositor_glass: bool) {
    let alpha = opacity(tint);
    let key = Key { w, h, radius, mat: Mat::Bar as u8, tint, light, native_alpha: alpha, compositor_glass, ..Key::default() };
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
            if compositor_glass { bevel(&mut bg, &e.spans, w, h, radius, light); }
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
    fn specular_rim_preserves_clear_center_and_transparent_corners() {
        let h = 44; let w = 100; let r = 18;
        let mut plain = vec![0; (w*h) as usize];
        let mut glass = plain.clone();
        base(100 as HWND, &mut plain, w,h,r,35,false,true);
        base_with_glass(101 as HWND, &mut glass,w,h,r,35,false,true,true);
        assert_eq!(glass[(h/2*w+w/2) as usize],plain[(h/2*w+w/2) as usize]);
        assert_eq!(glass[0],plain[0]);
        assert!(glass[(w/2) as usize] > plain[(w/2) as usize]);
        assert!(glass[(w/2) as usize] > glass[((h-1)*w+w/2) as usize]);
        assert!(glass.iter().all(|p| [0,8,16].iter().all(|&s| (p >> s & 255) <= p >> 24)));
        CACHE.with_borrow(|cache| { let e=&cache[&101]; assert!(e.key.compositor_glass && e.cap_px.is_empty() && e.asked.is_none()); });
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
