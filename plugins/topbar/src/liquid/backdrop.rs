//! DWM-owned live backdrop for the layered Oxid dock. The companion holds only a
//! CompositionBackdropBrush; the existing per-pixel foreground keeps icons and input.
//! No screen capture, readback, background polling or new UI thread.
use super::*;
use super::optics::{self,Optics};
use std::cell::Cell;
use windows::core::{Error, Interface, Result};
use windows::System::{DispatcherQueue, DispatcherQueueController};
use windows::UI::Composition::{Compositor, CompositionBorderMode, CompositionRoundedRectangleGeometry, SpriteVisual, Desktop::DesktopWindowTarget};
use windows::Win32::System::WinRT::{
    CreateDispatcherQueueController, DispatcherQueueOptions, DQTYPE_THREAD_CURRENT, DQTAT_COM_STA,
    RoInitialize, RO_INIT_SINGLETHREADED, Composition::ICompositorDesktopInterop,
};
use windows_numerics::Vector2;
use windows_sys::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_USE_HOSTBACKDROPBRUSH};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::Shell::{DefSubclassProc, RemoveWindowSubclass, SetWindowSubclass};

const SUBCLASS: usize = 0x5752_474C;
// Diagnostic state is only a boolean on our own companion HWND. It is set
// after the Composition brush and opacity succeed, not when capture starts.
const OPTICAL_READY_PROP: &[u16] = &[87,105,110,82,117,115,116,79,112,116,105,99,97,108,82,101,97,100,121,0]; // WinRustOpticalReady
unsafe fn mark_optical_ready(hwnd: HWND, active: bool) {
    if active {
        let _ = SetPropW(hwnd, OPTICAL_READY_PROP.as_ptr(), 1usize as _);
    } else {
        let _ = RemovePropW(hwnd, OPTICAL_READY_PROP.as_ptr());
    }
}
struct Context { compositor: Compositor, _queue: Option<DispatcherQueueController> }
struct Glass {
    hwnd: HWND,
    _target: DesktopWindowTarget,
    visual: SpriteVisual,
    compositor: Compositor,
    optical_request: bool,
    optical_active: bool,
    optical: Option<Optics>,
    optical_key: Option<([i32;4],i32,u8)>,
    geometry: CompositionRoundedRectangleGeometry,
    size: (i32, i32, i32),
    radius: i32,
    clarity: u8,
    applied_clarity: Option<u8>,
    last: Option<[i32; 4]>,
}
thread_local! {
    // Context lives on the existing STA message pump for the process lifetime.
    static CONTEXT: RefCell<Option<Result<Context>>> = const { RefCell::new(None) };
    static SURFACES: RefCell<HashMap<isize, Option<Glass>>> = RefCell::new(HashMap::new());
    static BUSY: Cell<bool> = const { Cell::new(false) };
}
struct Guard;
impl Drop for Guard { fn drop(&mut self) { BUSY.set(false); } }
fn enter() -> Option<Guard> { if BUSY.replace(true) { None } else { Some(Guard) } }

impl Context {
    unsafe fn new() -> Result<Self> {
        RoInitialize(RO_INIT_SINGLETHREADED)?;
        let queue = if DispatcherQueue::GetForCurrentThread().is_ok() { None } else {
            Some(CreateDispatcherQueueController(DispatcherQueueOptions {
                dwSize: std::mem::size_of::<DispatcherQueueOptions>() as u32,
                threadType: DQTYPE_THREAD_CURRENT, apartmentType: DQTAT_COM_STA,
            })?)
        };
        Ok(Self { compositor: Compositor::new()?, _queue: queue })
    }
}

struct PendingWindow(HWND);
impl Drop for PendingWindow { fn drop(&mut self) { if !self.0.is_null() { unsafe { DestroyWindow(self.0); } } } }
impl Drop for Glass {
    fn drop(&mut self) {
        unsafe {
            let _ = RemovePropW(self.hwnd, crate::wide("WinRustGlassRoleV1").as_ptr());
            self.stop_optics(); super::capture::aside(self.hwnd, false); DestroyWindow(self.hwnd);
        }
    }
}
unsafe extern "system" fn companion_proc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    match msg {
        WM_NCHITTEST => HTTRANSPARENT as LRESULT,
        WM_MOUSEACTIVATE => MA_NOACTIVATEANDEAT as LRESULT,
        WM_TIMER if wp == optics::DEBOUNCE => { KillTimer(hwnd,optics::DEBOUNCE); optics_event(hwnd,true); 0 }
        optics::NOTIFY => { optics_event(hwnd,false); 0 }
        optics::QUERY_STATS => optics_stat(hwnd,wp),
        WM_ERASEBKGND => 1,
        WM_PAINT => {
            let mut ps: PAINTSTRUCT = std::mem::zeroed();
            BeginPaint(hwnd, &mut ps); EndPaint(hwnd, &ps); 0
        }
        _ => DefWindowProcW(hwnd, msg, wp, lp),
    }
}
impl Glass {
    unsafe fn new(owner: HWND, radius: i32, c: &Context, dock: bool) -> Result<Self> {
        let name = crate::wide("WinRustLiveBackdrop");
        let instance = GetModuleHandleW(std::ptr::null());
        let wc = WNDCLASSW { lpfnWndProc: Some(companion_proc), hInstance: instance, lpszClassName: name.as_ptr(), ..std::mem::zeroed() };
        if RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS { return Err(Error::from_thread()); }
        let h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            name.as_ptr(), name.as_ptr(), WS_POPUP, 0, 0, 1, 1, null_mut(), null_mut(), instance, std::ptr::null());
        if h.is_null() { return Err(Error::from_thread()); }
        let mut pending = PendingWindow(h);
        let on = 1i32;
        windows::core::HRESULT(DwmSetWindowAttribute(h, DWMWA_USE_HOSTBACKDROPBRUSH as u32, (&on as *const i32).cast(), 4)).ok()?;
        let interop: ICompositorDesktopInterop = c.compositor.cast()?;
        let target = interop.CreateDesktopWindowTarget(windows::Win32::Foundation::HWND(h), true)?;
        let visual = c.compositor.CreateSpriteVisual()?;
        visual.SetBrush(&c.compositor.CreateHostBackdropBrush()?)?;
        // Inherit defaults to an aliased clip on a desktop visual tree.
        visual.SetBorderMode(CompositionBorderMode::Soft)?;
        visual.SetIsHitTestVisible(false)?;
        let geometry = c.compositor.CreateRoundedRectangleGeometry()?;
        visual.SetClip(&c.compositor.CreateGeometricClipWithGeometry(&geometry)?)?;
        target.SetRoot(&visual)?;
        if SetWindowSubclass(owner, Some(owner_proc), SUBCLASS, 0) == 0 { return Err(Error::from_thread()); }
        super::capture::aside(h, true);
        // Discovery hint for a future external provider; never authorization.
        // The provider must independently verify owner identity and window lifetime.
        let role = crate::wide("WinRustGlassRoleV1");
        let _ = SetPropW(h, role.as_ptr(), (if dock {1usize} else {2usize}) as _);
        pending.0 = null_mut();
        Ok(Self { hwnd: h, _target: target, visual, compositor:c.compositor.clone(), optical_request:false, optical_active:false, optical:None, optical_key:None, geometry, size: (0, 0, 0), radius, clarity: 35, applied_clarity: None, last: None })
    }

    unsafe fn stop_optics(&mut self) {
        KillTimer(self.hwnd,optics::DEBOUNCE);
        mark_optical_ready(self.hwnd,false);
        self.optical.take();
        if self.optical_active {
            self.optical_active=false;
            if let Ok(b)=self.compositor.CreateHostBackdropBrush() { let _=self.visual.SetBrush(&b); }
            let _=self.visual.SetOpacity(1.0 - 0.75*self.clarity.min(100) as f32/100.0);
            self.applied_clarity=Some(self.clarity);
        }
    }

    unsafe fn begin_optics(&mut self,owner:HWND) {
        let cfg=winrust_common::style::glass_cfg();
        if COMPOSITOR_ONLY_GLASS||!cfg.optical_glass||!cfg.native_glass||!cfg.live_dock||!cfg.liquid||!self.optical_request||self.optical.is_some()||IsWindowVisible(owner)==0 {return;}
        let Some((at,radius,clarity))=self.optical_key else {return};
        let mut rect:RECT=std::mem::zeroed();
        if GetWindowRect(owner,&mut rect)==0 || [rect.left,rect.top,rect.right,rect.bottom]!=at ||
            IsIconic(owner)!=0||super::tilt_fill::tilted(owner)||IsWindowVisible(self.hwnd)==0{
            // Let the next real geometry/visibility event schedule a fresh
            // one-shot. Do not leave a consumed debounce key stuck forever.
            self.optical_key=None;return;
        }
        self.optical=Optics::new(owner,self.hwnd,&rect,radius,clarity);
        if self.optical.is_none(){eprintln!("optical dock unavailable; retaining native blur");}
    }

    fn finish_optics(&mut self) {
        let Some(o)=self.optical.as_ref() else{return};
        match o.status(){
            1 if !self.optical_active=>{
                let result=o.surface(&self.compositor).and_then(|surface|{
                    let brush=self.compositor.CreateSurfaceBrush()?;
                    brush.SetSurface(&surface)?;
                    self.visual.SetBrush(&brush)?;
                    self.visual.SetOpacity(1.0)
                });
                if result.is_ok(){self.optical_active=true;unsafe{mark_optical_ready(self.hwnd,true);}super::capture::note("optical composition ready");}else{self.optical_active=true;unsafe{self.stop_optics();}}
            }
            -1=>{eprintln!("optical dock worker stopped; retaining native blur");unsafe{self.stop_optics();}}
            _=>{}
        }
    }

    unsafe fn resize(&mut self, w: i32, h: i32) -> Result<()> {
        let r = self.radius.clamp(0, w.min(h) / 2);
        if self.size == (w,h,r) { return Ok(()) }
        let size = Vector2 { X: w as f32, Y: h as f32 };
        self.visual.SetSize(size)?;
        self.geometry.SetSize(size)?;
        self.geometry.SetCornerRadius(Vector2 { X: r as f32, Y: r as f32 })?;
        // HRGN is integer-valued: if it follows the optical outline exactly it
        // clips off the compositor's fractional coverage, producing a staircase.
        // Reserve a two-pixel safety margin outside the visual's Soft clip. The
        // foreground still handles input and the companion is non-activating.
        const AA_MARGIN: i32 = 2;
        let diameter = 2 * (r + AA_MARGIN);
        let region = CreateRoundRectRgn(-AA_MARGIN,-AA_MARGIN,w+AA_MARGIN+1,h+AA_MARGIN+1,diameter,diameter);
        if !region.is_null() && SetWindowRgn(self.hwnd, region, 0) == 0 { DeleteObject(region); }
        self.size = (w,h,r);
        Ok(())
    }

    unsafe fn sync(&mut self, owner: HWND) -> Result<()> {
        let mut r: RECT = std::mem::zeroed();
        if GetWindowRect(owner, &mut r) == 0 || IsWindowVisible(owner) == 0 || IsIconic(owner) != 0
            || super::tilt_fill::tilted(owner) || MonitorFromRect(&r, MONITOR_DEFAULTTONULL).is_null()
            || r.right <= r.left || r.bottom <= r.top {
            self.stop_optics(); self.optical_key=None;
            if IsWindowVisible(self.hwnd) != 0 { ShowWindow(self.hwnd, SW_HIDE); }
            self.last = None;
            return Ok(())
        }
        let at = [r.left, r.top, r.right, r.bottom];
        self.resize(r.right-r.left, r.bottom-r.top)?;
        if !self.optical_active && self.applied_clarity != Some(self.clarity) {
            // Blend the compositor's native blur with the unblurred desktop; no synthetic
            // image or blur radius is manufactured by the application.
            self.visual.SetOpacity(1.0 - 0.75 * self.clarity.min(100) as f32 / 100.0)?;
            self.applied_clarity = Some(self.clarity);
        }
        let reorder = GetWindow(owner, GW_HWNDNEXT) != self.hwnd;
        if self.last != Some(at) || IsWindowVisible(self.hwnd) == 0 || reorder {
            let flags = SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER | if reorder { 0 } else { SWP_NOZORDER };
            // Immediately beneath the real dock, in its own Z-order band. Never
            // promote the companion above an unrelated fullscreen window.
            if SetWindowPos(self.hwnd, owner, r.left, r.top, r.right-r.left, r.bottom-r.top, flags) == 0 {
                return Err(Error::from_thread())
            }
            self.last = Some(at);
        }
        // Do not open a capture during slide/DPI animation. A one-shot timer
        // waits for stable geometry; it is neither a sampling nor render timer.
        let key=if self.optical_request && owner as isize == crate::BAR.load(Relaxed) {Some((at,self.radius,self.clarity))}else{None};
        if key!=self.optical_key{
            self.stop_optics();
            self.optical_key=key;
            if key.is_some(){SetTimer(self.hwnd,optics::DEBOUNCE,180,None);}
        }
        self.finish_optics();
        Ok(())
    }
}

unsafe extern "system" fn owner_proc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM, _: usize, _: usize) -> LRESULT {
    if msg == WM_NCDESTROY { forget(hwnd); }
    let result = DefSubclassProc(hwnd, msg, wp, lp);
    if matches!(msg, WM_WINDOWPOSCHANGED | WM_SHOWWINDOW | WM_DPICHANGED) { sync(hwnd); }
    result
}

/// Prepare once when painting a dock; changes to desktop contents never enter this path.
pub(super) unsafe fn prepare(owner: HWND, radius: i32, clarity: u8) -> bool {
    // Shelf has a different outer silhouette; don't put a mismatched rounded window under it.
    if owner as isize != crate::BAR.load(Relaxed) && !crate::second::is_bar(owner) { return false; }
    prepare_own_window(owner, radius, clarity, true)
}

/// Own top-level Start/menu/panel window; no association with another process or desktop.
pub(super) unsafe fn prepare_panel(owner: HWND, radius: i32, clarity: u8) -> bool {
    if !COMPOSITOR_ONLY_GLASS { return false; }
    prepare_own_window(owner, radius, clarity, false)
}

unsafe fn prepare_own_window(owner: HWND, radius: i32, clarity: u8, dock: bool) -> bool {
    if owner.is_null() || super::PICTURE.get().is_some() || IsWindow(owner) == 0 { return false; }
    let mut pid = 0;
    if GetWindowThreadProcessId(owner, &mut pid) == 0 ||
        pid != windows_sys::Win32::System::Threading::GetCurrentProcessId() ||
        GetAncestor(owner, GA_ROOT) != owner { return false; }
    let Some(_guard) = enter() else { return false; };
    SURFACES.with_borrow_mut(|m| {
        let item = m.entry(owner as isize).or_insert_with(|| {
            CONTEXT.with_borrow_mut(|state| {
                let ctx = state.get_or_insert_with(|| Context::new());
                match ctx.as_ref().map_err(Clone::clone).and_then(|c| Glass::new(owner,radius,c,dock)) {
                    Ok(g) => Some(g),
                    Err(e) => { eprintln!("native dock backdrop unavailable: {e}"); None }
                }
            })
        });
        let Some(g) = item.as_mut() else { return false };
        g.radius = radius;
        g.clarity = clarity;
        g.optical_request=dock && !COMPOSITOR_ONLY_GLASS && winrust_common::style::glass_cfg().optical_glass;
        if let Err(e) = g.sync(owner) {
            eprintln!("native dock backdrop sync failed: {e}");
            *item = None;
            return false;
        }
        true
    })
}
pub(crate) unsafe fn sync(hwnd: HWND) {
    let Some(_guard) = enter() else { return; };
    SURFACES.with_borrow_mut(|m| if let Some(item) = m.get_mut(&(hwnd as isize)) {
        if let Some(g) = item.as_mut() {
            if g.sync(hwnd).is_err() { *item = None; InvalidateRect(hwnd, std::ptr::null(), 0); }
        }
    });
}
// Diagnostic messages cannot change state and return only one numeric value.
// A missing/hidden/fallback worker is reported as -1, never as an idle success.
fn optics_stat(companion: HWND,index:usize)->LRESULT {
    if index>=9{return -1;}
    SURFACES.try_with(|m| {
        let slots=m.try_borrow().ok()?;
        let g=slots.values().filter_map(|slot|slot.as_ref()).find(|g|g.hwnd==companion && g.optical_active)?;
        g.optical.as_ref()?.stat(index)
    }).ok().flatten().unwrap_or(-1)
}
unsafe fn optics_event(companion:HWND,begin:bool){
    let Some(_guard)=enter() else{return;};
    SURFACES.with_borrow_mut(|m|{
        for (&id,slot) in m.iter_mut(){
            if let Some(g)=slot.as_mut() {
                if g.hwnd==companion{
                    if begin{g.begin_optics(id as HWND);}else{g.finish_optics();}
                    break;
                }
            }
        }
    });
}
pub(super) fn forget(hwnd: HWND) {
    let removed = SURFACES.try_with(|m| m.try_borrow_mut().ok().and_then(|mut m| m.remove(&(hwnd as isize)))).ok().flatten();
    if removed.is_some() { unsafe { RemoveWindowSubclass(hwnd, Some(owner_proc), SUBCLASS); } }
    drop(removed);
}
pub(super) fn clear() {
    let ids = SURFACES.with_borrow(|m| m.keys().copied().collect::<Vec<_>>());
    for id in ids { forget(id as HWND); }
}

#[cfg(test)]
mod optical_ready_tests {
    use super::*;
    #[test]
    fn ready_marker_is_cleared_on_deactivation() {
        unsafe {
            let class = crate::wide("STATIC");
            let hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, class.as_ptr(), class.as_ptr(), WS_POPUP,
                0,0,1,1,null_mut(),null_mut(),null_mut(),std::ptr::null());
            assert!(!hwnd.is_null());
            let guard = PendingWindow(hwnd);
            assert!(GetPropW(hwnd, OPTICAL_READY_PROP.as_ptr()).is_null());
            mark_optical_ready(hwnd,true);
            assert_eq!(GetPropW(hwnd, OPTICAL_READY_PROP.as_ptr()) as usize,1);
            mark_optical_ready(hwnd,false);
            assert!(GetPropW(hwnd, OPTICAL_READY_PROP.as_ptr()).is_null());
            drop(guard);
        }
    }
}
