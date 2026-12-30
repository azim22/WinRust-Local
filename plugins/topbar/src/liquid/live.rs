//! Native translucent dock: Windows blends the cached premultiplied foreground against the
//! current desktop every composition frame. The optional native backdrop adds real blur;
//! a cached directional glass rim supplies the edge highlights without sampling pixels.
use super::*;
use super::capture::{CACHE, flat};
use super::fade::Key;

pub(crate) fn dock_live() -> bool {
    let cfg = winrust_common::style::glass_cfg();
    crate::style().glass() && cfg.liquid && (COMPOSITOR_ONLY_GLASS || cfg.live_dock)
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

/// Distance and outward normal of the rounded surface, evaluated on the narrow
/// glass edge only. This is independent material shading, not sampled refraction.
fn rim_geometry(x: i32, y: i32, w: i32, h: i32, radius: i32) -> (f32, f32, f32) {
    let r = radius.clamp(0, w.min(h) / 2) as f32;
    let (px, py) = (x as f32 + 0.5 - w as f32 * 0.5, y as f32 + 0.5 - h as f32 * 0.5);
    let (qx, qy) = (px.abs() - (w as f32 * 0.5 - r), py.abs() - (h as f32 * 0.5 - r));
    let (ox, oy) = (qx.max(0.0), qy.max(0.0));
    let len = ox.hypot(oy);
    let (nx, ny) = if len > 0.0001 {
        (ox / len * px.signum(), oy / len * py.signum())
    } else if qx > qy {
        (px.signum(), 0.0)
    } else {
        (0.0, py.signum())
    };
    (r - (len + qx.max(qy).min(0.0)), nx, ny)
}

fn bevel(pixels: &mut [u32], w: i32, h: i32, r: i32, light: bool, clarity: u8, mat: Mat) {
    let clear = f32::from(clarity.min(100)) / 100.0;
    let r = r.clamp(0, w.min(h) / 2);
    // The dock is shallow; a deeper bezel gives it a visible glass edge.
    // Large panels use a smaller, restrained rim so their content stays legible.
    let width = match mat {
        Mat::Bar => (h as f32 * (0.095 + 0.035 * clear)).clamp(2.5, 7.0),
        _ => (r as f32 * 0.27).clamp(2.0, 5.0),
    }.min((w.min(h) as f32 * 0.22).max(0.5));
    let edge = (width.ceil() as i32 + r + 1).min((w.min(h) + 1) / 2);
    let mut paint = |x: i32, y: i32| {
        let (depth, nx, ny) = rim_geometry(x, y, w, h, r);
        if depth > width || depth < -0.71 { return; }
        let p = &mut pixels[(y * w + x) as usize];
        let t = (depth / width).clamp(0.0, 1.0);
        // Local specular light from above-left follows the actual surface normal.
        // A soft inset shoulder is separated from the fine edge reflection.
        let facing = (-0.36 * nx - 0.93 * ny).clamp(-1.0, 1.0);
        let highlight = facing.max(0.0);
        let bounce = (-facing).max(0.0);
        let profile = (1.0 - t) * (1.0 - t);
        let fine = (1.0 - depth.max(0.0) / 1.45).clamp(0.0, 1.0);
        let shoulder = 4.0 * t * (1.0 - t) * (1.0 - t);
        let strength = 0.68 + 0.32 * clear;
        let dark = if light { 0.20 } else { 0.12 };
        *p = source_over(*p, [0, 0, 0], shoulder * (0.035 + dark * bounce));
        *p = source_over(*p, [255, 255, 255], strength *
            (profile * (0.07 + 0.30 * highlight) + fine * (0.06 + 0.23 * highlight + 0.08 * bounce)));
    };
    // No full-frame scan: only the bounding strips can intersect the rounded rim.
    // Keep the two side passes disjoint when the window is unusually small.
    for y in 0..h {
        if y < edge || y >= h - edge {
            for x in 0..w { paint(x, y); }
        } else {
            let side = edge.min(w);
            for x in 0..side { paint(x, y); }
            for x in (w - side).max(side)..w { paint(x, y); }
        }
    }
}

/// 8x8 subpixel coverage for only the pixels that cross the circular boundary.
/// Fully covered or empty pixels take the fast path. The mask multiplies every
/// premultiplied channel including the existing alpha, never adds opacity.
fn coverage(x: i32, y: i32, radius: i32) -> u8 {
    let r = radius as f32;
    let dx = x as f32 + 0.5 - r;
    let dy = y as f32 + 0.5 - r;
    let distance = dx.hypot(dy);
    const HALF_DIAGONAL: f32 = std::f32::consts::FRAC_1_SQRT_2;
    if distance <= r - HALF_DIAGONAL { return 255 }
    if distance >= r + HALF_DIAGONAL { return 0 }
    let mut inside = 0u32;
    for sy in 0..8 {
        let dy = y as f32 + (sy as f32 + 0.5) / 8.0 - r;
        for sx in 0..8 {
            let dx = x as f32 + (sx as f32 + 0.5) / 8.0 - r;
            inside += u32::from(dx*dx + dy*dy <= r*r);
        }
    }
    ((inside*255+32)/64) as u8
}
fn mask_native(px: &mut [u32], w: i32, h: i32, radius: i32) -> Vec<(i32,i32)> {
    let r = radius.clamp(0, w.min(h)/2);
    let mut spans = vec![(0,w);h as usize];
    if r == 0 { return spans }
    for y in 0..h {
        let cy = if y < r { y } else if y >= h-r { h-1-y } else { continue };
        let mut first=r;
        for x in 0..r {
            let a=coverage(x,cy,r);
            if a==255 { first=first.min(x);continue }
            for i in [(y*w+x) as usize,(y*w+w-1-x) as usize] {
                px[i]=scale_alpha(px[i],a);
            }
        }
        spans[y as usize]=(first,w-first);
    }
    spans
}

#[cfg(test)]
pub(super) fn base(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool) {
    base_with_glass(hwnd,frame,w,h,radius,tint,light,live,false,35)
}

pub(super) fn base_with_glass(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool, compositor_glass: bool, clarity: u8) {
    base_material(hwnd,frame,w,h,radius,tint,light,live,compositor_glass,Mat::Bar,clarity)
}

pub(super) fn base_material(hwnd: HWND, frame: &mut [u32], w: i32, h: i32, radius: i32, tint: u8, light: bool, live: bool, compositor_glass: bool, mat: Mat, clarity: u8) {
    let alpha = opacity(tint);
    let key = Key { w, h, radius, mat: mat as u8, tint, clarity: if compositor_glass { clarity } else { 0 }, light, native_alpha: alpha, compositor_glass, ..Key::default() };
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
            let mut bg = vec![0xFF00_0000 | flat(mat, light); frame.len()];
            bg.iter_mut().for_each(|p| *p = scale_alpha(*p, alpha));
            if compositor_glass { bevel(&mut bg, w, h, radius, light, clarity, mat); }
            e.spans = mask_native(&mut bg, w, h, radius);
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
        base_with_glass(101 as HWND, &mut glass,w,h,r,35,false,true,true,35);
        assert_eq!(glass[(h/2*w+w/2) as usize],plain[(h/2*w+w/2) as usize]);
        assert_eq!(glass[0],plain[0]);
        assert!(glass[(w/2) as usize] > plain[(w/2) as usize]);
        assert!(glass[(w/2) as usize] > glass[((h-1)*w+w/2) as usize]);
        assert!(glass.iter().all(|p| [0,8,16].iter().all(|&s| (p >> s & 255) <= p >> 24)));
        CACHE.with_borrow(|cache| { let e=&cache[&101]; assert!(e.key.compositor_glass && e.cap_px.is_empty() && e.asked.is_none()); });
    }

    #[test]
    fn subpixel_mask_retains_underlying_alpha_and_mirrors_corners() {
        for r in [5, 11, 18, 27] {
            let (w,h)=(120,2*r+4);
            let mut pixels=vec![0x80402010;(w*h) as usize];
            let spans=mask_native(&mut pixels,w,h,r);
            assert!(pixels.iter().any(|p| p>>24>0 && p>>24<128));
            for y in 0..h { for x in 0..w {
                let p=pixels[(y*w+x) as usize];
                assert_eq!(p,pixels[(y*w+w-1-x) as usize]);
                assert_eq!(p,pixels[((h-1-y)*w+x) as usize]);
                assert!(p>>24<=128);
                assert!([0,8,16].iter().all(|&s|(p>>s&255)<=p>>24));
                if x>=spans[y as usize].0 && x<spans[y as usize].1 { assert_eq!(p,0x80402010); }
            }}
        }
    }

    #[test]
    fn specular_band_is_continuous_at_fractional_corner_coverage() {
        let (w,h,r)=(100,44,18);
        let mut unmasked=vec![0x80402010;(w*h) as usize];
        bevel(&mut unmasked,w,h,r,false,35,Mat::Bar);
        let mut masked=unmasked.clone();
        mask_native(&mut masked,w,h,r);
        let mut partial=0;
        for y in 0..r { for x in 0..r {
            let a=coverage(x,y,r);
            if a>0 && a<255 {
                let k=(y*w+x) as usize;
                assert_eq!(masked[k],scale_alpha(unmasked[k],a));
                assert!(unmasked[k]>0x80402010);
                partial+=1;
            }
        }}
        assert!(partial>=r);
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
