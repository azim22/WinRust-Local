#![allow(unsafe_op_in_unsafe_fn)]
// Compact browser caption: real BUTTON controls keep standard accessible names and system-window commands.
// Leave the window's WS_OVERLAPPEDWINDOW style intact so Alt+Space, resize borders and fullscreen restoration still work.
use super::*;
use windows_sys::Win32::UI::Controls::{DRAWITEMSTRUCT, ODS_FOCUS, ODS_HOTLIGHT, ODS_SELECTED};

pub(crate) const MIN_ID: u32 = 0x7a01;
const MAX_ID: u32 = 0x7a02;
const CLOSE_ID: u32 = 0x7a03;
const IDS: [u32; 3] = [MIN_ID, MAX_ID, CLOSE_ID];
thread_local! { static READY: Cell<bool> = const { Cell::new(false) }; }

pub(crate) unsafe fn enabled(h: HWND) -> bool {
    READY.get() && !h.is_null() && (GetWindowLongW(h, GWL_STYLE) as u32 & WS_CAPTION) == WS_CAPTION
}

/// Extend only the caption into the client. Keep the non-client resize insets returned by Windows,
/// including the maximized-window inset, rather than extending the file list over those borders.
pub(crate) fn caption_client_top(outer: RECT, normal: RECT) -> i32 {
    let border = (normal.left - outer.left).max(outer.right - normal.right).max(0);
    outer.top.saturating_add(border).min(normal.top)
}
pub(crate) unsafe fn nc_calc(h: HWND, wp: WPARAM, lp: LPARAM) -> LRESULT {
    if !enabled(h) || lp == 0 { return DefWindowProcW(h, WM_NCCALCSIZE, wp, lp); }
    // The first rectangle is the proposed client rectangle in both documented forms of this message.
    let r = lp as *mut RECT;
    let outer = *r;
    DefWindowProcW(h, WM_NCCALCSIZE, wp, lp);
    (*r).top = caption_client_top(outer, *r);
    0
}

pub(crate) unsafe fn hit_test(h: HWND, wp: WPARAM, lp: LPARAM) -> LRESULT {
    let hit = DefWindowProcW(h, WM_NCHITTEST, wp, lp);
    if hit != HTCLIENT as isize { return hit; }
    let mut pt = POINT { x: (lp & 0xffff) as i16 as i32, y: ((lp >> 16) & 0xffff) as i16 as i32 };
    let chrome = ST.with(|s| s.try_borrow().map_or(ptr::null_mut(), |s| s.tab));
    if !chrome.is_null() {
        ScreenToClient(chrome, &mut pt);
        let mut r: RECT = std::mem::zeroed();
        GetClientRect(chrome, &mut r);
        let n = ST.with(|s| s.try_borrow().map_or(1, |s| s.tabs.len()));
        if drag_region(&layout(r.right, n), pt.x, pt.y) { return HTCAPTION as isize; }
    }
    hit
}

pub(crate) fn controls(cw: i32) -> [RECT; 3] {
    let w = sc(46).min((cw.max(0))/3);
    [0, 1, 2].map(|i| rc(cw - (3-i)*w, 0, cw - (2-i)*w, sc(40)))
}

pub(crate) unsafe fn create(h: HWND) {
    let inst = GetModuleHandleW(ptr::null());
    let mut ok = true;
    for (id, name) in IDS.into_iter().zip([t!("Свернуть", "Minimize"), t!("Развернуть или восстановить", "Maximize or restore"), t!("Закрыть окно", "Close window")]) {
        let button = CreateWindowExW(0, w("BUTTON").as_ptr(), w(name).as_ptr(), WS_CHILD | WS_TABSTOP | BS_OWNERDRAW as u32,
            0, 0, 0, 0, h, id as usize as _, inst, ptr::null());
        ok &= !button.is_null();
    }
    READY.set(ok);
}

/// Only collapse the native frame after all three replacement controls exist. A failed control creation keeps Windows' own caption.
pub(crate) unsafe fn activate(h: HWND) {
    if !enabled(h) { return; }
    SetWindowPos(h, ptr::null_mut(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

pub(crate) unsafe fn place(h: HWND) {
    let mut r: RECT = std::mem::zeroed();
    GetClientRect(h, &mut r);
    let visible = enabled(GetParent(h));
    for (id, b) in IDS.into_iter().zip(controls(r.right)) {
        let child = GetDlgItem(h, id as i32);
        if !child.is_null() {
            SetWindowPos(child, ptr::null_mut(), b.left, b.top, b.right-b.left, b.bottom-b.top,
                SWP_NOZORDER | SWP_NOACTIVATE | if visible { SWP_SHOWWINDOW } else { SWP_HIDEWINDOW });
            InvalidateRect(child, ptr::null(), 0);
        }
    }
}

pub(crate) unsafe fn command(h: HWND, wp: WPARAM) -> bool {
    if (wp >> 16) != 0 { return false; }
    let parent = GetParent(h);
    let cmd = match (wp & 0xffff) as u32 {
        MIN_ID => SC_MINIMIZE,
        MAX_ID => if IsZoomed(parent) != 0 { SC_RESTORE } else { SC_MAXIMIZE },
        CLOSE_ID => SC_CLOSE,
        _ => return false,
    };
    PostMessageW(parent, WM_SYSCOMMAND, cmd as usize, 0);
    true
}

pub(crate) unsafe fn draw(h: HWND, lp: LPARAM) -> bool {
    if lp == 0 { return false; }
    let d = &*(lp as *const DRAWITEMSTRUCT);
    if !IDS.contains(&d.CtlID) { return false; }
    let hot = d.itemState & (ODS_SELECTED | ODS_HOTLIGHT) != 0;
    let close = d.CtlID == CLOSE_ID;
    let bg = if hot && close { winrust_common::style::rgb(196, 43, 28) } else if hot { pal().hover } else { pal().bg };
    fill_rect_solid(d.hDC, &d.rcItem, bg);
    let glyph = match d.CtlID {
        MIN_ID => "\u{E921}",
        MAX_ID => if IsZoomed(GetParent(h)) != 0 { "\u{E923}" } else { "\u{E922}" },
        _ => "\u{E8BB}",
    };
    let f = font(12, 400, winrust_common::style::icon_face()) as HFONT;
    let old = SelectObject(d.hDC, f);
    SetBkMode(d.hDC, TRANSPARENT as i32);
    text(d.hDC, glyph, d.rcItem, if hot && close { 0xffffff } else { pal().text }, DT_CENTER);
    SelectObject(d.hDC, old);
    DeleteObject(f);
    if d.itemState & ODS_FOCUS != 0 {
        let mut r = d.rcItem; InflateRect(&mut r, -sc(3), -sc(3)); DrawFocusRect(d.hDC, &r);
    }
    true
}

pub(crate) fn drag_region(l: &Layout, x: i32, y: i32) -> bool {
    y >= 0 && y < sc(40) && x >= 0 && x < l.caption[0].left &&
        !l.tabs.iter().any(|r| inside(r, x, y)) && !inside(&l.plus, x, y) && !inside(&l.tab_menu, x, y)
}

#[cfg(test)]
#[test]
fn caption_extends_only_title_not_resize_inset() {
    let outer = rc(0, 0, 1000, 700);
    assert_eq!(caption_client_top(outer, rc(8, 31, 992, 692)), 8);
    assert_eq!(caption_client_top(rc(-8,-8,1928,1043), rc(0,23,1920,1035)), 0);
}
