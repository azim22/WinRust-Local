//! Optical material for the actual Oxid settings sheets. All light and refraction
//! draw from the application's own render tree (the loaded wallpaper asset or
//! its generated fallback). This module never reads the desktop/window surface.
//! The dock preview is separate, so its tint/clarity remain independently editable.

use crate::accent::hex;
use rust_glass::prelude::*;

#[derive(Clone, Copy)]
pub(crate) enum PanelRole {
    Navigation,
    Content,
}

pub(crate) fn panel_material(ctx: &Context, role: PanelRole) -> Material {
    // A single real optical sheet per pane: transmit enough of the app-owned
    // scene to see displaced detail, rather than burying the lens under a
    // nearly opaque face. Text-heavy cards below use local translucent fills.
    let mut m = match role {
        PanelRole::Navigation => Material {
            refraction: 36.0,
            depth: 16.0,
            outer_refraction: 4.5,
            outer_depth: 3.0,
            dispersion: 0.055,
            blur: 3.6,
            light_range: (0.58, 0.98),
            dark_range: (0.06, 0.47),
            saturation: 1.28,
            rim: 0.96,
            rim_width: 1.35,
            rim_base: 0.30,
            dark_edge: 0.18,
            inner_glow: 0.085,
            shadow: 0.16,
            shadow_radius: 15.0,
            shadow_y: 5.0,
            ..Material::THICK
        },
        PanelRole::Content => Material {
            refraction: 42.0,
            depth: 20.0,
            outer_refraction: 5.0,
            outer_depth: 3.5,
            dispersion: 0.04,
            blur: 4.5,
            light_range: (0.60, 0.98),
            dark_range: (0.055, 0.62),
            saturation: 1.24,
            rim: 0.96,
            rim_width: 1.3,
            rim_base: 0.27,
            dark_edge: 0.16,
            inner_glow: 0.07,
            shadow: 0.20,
            shadow_radius: 20.0,
            shadow_y: 7.0,
            ..Material::THICK
        },
    };
    // No broad backdrop sampling for tinted shadows/spill. The clearer edge
    // may use the existing spectral supersampling on its narrow curved band,
    // while the body stays on the cheaper filtered path. No extra glass pass.
    m.light_spill = 0.0;
    m.shadow_tint = 0.0;
    // The dock's tint slider must not make the actual settings sheets bright
    // or hard to read. The engine's reduced-transparency route is retained.
    m.glass_tint_response = if ctx.theme.reduce_transparency { 1.0 } else { 0.0 };
    if ctx.theme.increase_contrast {
        m.dark_range.1 = m.dark_range.1.min(0.40);
        m.light_range.0 = m.light_range.0.max(0.78);
    }
    if ctx.theme.reduce_transparency {
        m.refraction = 0.0;
        m.outer_refraction = 0.0;
        m.dispersion = 0.0;
        m.dark_range = (0.08, 0.23);
        m.light_range = (0.88, 1.0);
    }
    m
}

/// Oxid-only text-section fill. The enclosing panel already refracts the
/// wallpaper, so adding another optical layer would distort/darken it twice.
/// The previous standard card was 88% opaque; transmit part of the optical
/// sheet through the existing card shape and keep coverage behind its labels.
pub(crate) fn section(ui: &mut Ui, title: &str, f: impl FnOnce(&mut Ui)) {
    let dark = ui.surface.darkness() > 0.5;
    let opacity = if ui.ctx.theme.reduce_transparency {
        0.94
    } else if ui.ctx.theme.increase_contrast {
        0.76
    } else {
        0.55
    };
    let fill = if dark { Color::gray(0.065).alpha(opacity) } else { Color::white(opacity) };
    ui.card_with_fill(fill, |ui| {
        let style = TextStyle::new(ui.ctx.theme.body_size + 1.0).weight(Weight::Semibold);
        let color = ui.surface.text_color();
        ui.styled_text(title, style, color);
        f(ui);
    });
}

/// Ambient background for the no-wallpaper case. The larger softly colored
/// shapes supply visible spatial detail near sheet edges; they are ordinary
/// background geometry, not a fake copy of what lies behind an HWND.
pub(crate) fn fallback_scene(ctx: &mut Context, screen: Rect) {
    let w = screen.width();
    let h = screen.height();
    if w <= 0.0 || h <= 0.0 {
        return;
    }
    let (x, y) = (screen.min.x, screen.min.y);
    let mut bg = ctx.background();
    bg.gradient(screen.expand(64.0), 0.0, hex(0x254B5B), hex(0x574051), vec2(0.68, 0.72));
    bg.gradient(
        rect(x - w * 0.15, y + h * 0.16, w * 0.95, h * 0.32),
        (h * 0.13).clamp(24.0, 80.0),
        hex(0x80C3C7).alpha(0.79),
        hex(0x5588A3).alpha(0.48),
        vec2(0.9, 0.32),
    );
    bg.gradient(
        rect(x + w * 0.28, y + h * 0.61, w * 0.88, h * 0.26),
        (h * 0.11).clamp(20.0, 68.0),
        hex(0xD3A17C).alpha(0.68),
        hex(0x8D87BE).alpha(0.42),
        vec2(0.95, 0.2),
    );
}
