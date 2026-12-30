//! Opt-in worker interface. The Rust dock owns the window lifecycle, display-affinity
//! leases and Composition visual; the native worker owns only WGC and the D3D context.
use super::*;
use windows::core::{Interface, Result};
use windows::UI::Composition::{Compositor, ICompositionSurface};
#[cfg(target_env = "msvc")]
use std::ffi::c_void;

pub(super) const NOTIFY: u32 = WM_APP + 0x371;
pub(super) const QUERY_STATS: u32 = WM_APP + 0x372;
pub(super) const DEBOUNCE: usize = 0x474C;
#[cfg(target_env = "msvc")]
unsafe extern "C" {
    fn wr_optics_start(owner: HWND, companion: HWND, rect: *const RECT, radius: i32, clarity: i32, notify: u32) -> *mut c_void;
    fn wr_optics_status(handle: *mut c_void) -> i32;
    fn wr_optics_surface(handle: *mut c_void, compositor: *mut c_void, output: *mut *mut c_void) -> i32;
    fn wr_optics_stats(handle: *mut c_void, output: *mut u64);
    fn wr_optics_stop(handle: *mut c_void);
}
pub(super) struct Optics {
    #[cfg(target_env = "msvc")]
    handle: *mut c_void,
    #[cfg(target_env = "msvc")]
    _leases: [super::affinity::AffinityGuard;2],
}
impl Optics {
    pub(super) unsafe fn new(owner: HWND, companion: HWND, rect: &RECT, radius:i32, clarity:u8) -> Option<Self> {
        #[cfg(target_env = "msvc")] {
            // Only our own dock and compositor companion are excluded, before capture.
            let leases=[super::affinity::AffinityGuard::new(owner)?,super::affinity::AffinityGuard::new(companion)?];
            let h=wr_optics_start(owner,companion,rect,radius,i32::from(clarity),NOTIFY);
            if h.is_null(){return None;}
            super::capture::note("optical capture started");
            Some(Self{handle:h,_leases:leases})
        }
        #[cfg(not(target_env = "msvc"))] { let _=(owner,companion,rect,radius,clarity);None }
    }
    pub(super) fn status(&self)->i32 {
        #[cfg(target_env = "msvc")] {unsafe{wr_optics_status(self.handle)}}
        #[cfg(not(target_env = "msvc"))] {-1}
    }
    // Read-only, bounded scalar snapshot. No caller-supplied pointer or pixel data.
    pub(super) fn stat(&self, index: usize)->Option<isize> {
        #[cfg(target_env = "msvc")] {
            let mut counts=[0u64;9];
            unsafe {wr_optics_stats(self.handle,counts.as_mut_ptr());}
            counts.get(index).and_then(|&n|isize::try_from(n).ok())
        }
        #[cfg(not(target_env = "msvc"))] {let _=index;None}
    }
    pub(super) fn surface(&self,c:&Compositor)->Result<ICompositionSurface> {
        #[cfg(target_env = "msvc")] {
            let mut raw=null_mut();
            let ok=unsafe{wr_optics_surface(self.handle,c.as_raw(),&mut raw)};
            if ok!=0&&!raw.is_null(){return Ok(unsafe{ICompositionSurface::from_raw(raw)});}
        }
        let _=c;
        Err(windows::core::Error::from(windows::core::HRESULT(0x80004005u32 as i32)))
    }
}
impl Drop for Optics {
    fn drop(&mut self) {
        // Signal first, without joining the GPU worker on the UI thread; the
        // affinity leases are restored as the fields are dropped immediately.
        #[cfg(target_env = "msvc")] unsafe {
            if std::env::var_os("WINRUST_GLASS_TRACE").is_some() {
                let mut counts=[0u64;9];wr_optics_stats(self.handle,counts.as_mut_ptr());
                super::capture::note(&format!("optical stop: frames={} compares={} presents={} skipped={} adapter_luid={:016x} monitor_adapter={} interval_100ns={} idle={} cadence_changes={}",counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6],counts[7],counts[8]));
            }
            wr_optics_stop(self.handle);
        }
    }
}

#[cfg(all(test, target_env = "msvc"))]
mod shader_tests {
    unsafe extern "C" { fn wr_optics_shader_test(output: *mut u32) -> i32; }
    #[test]
    fn shipping_shader_bends_a_synthetic_edge_and_keeps_rounded_coverage() {
        let mut report = [0u32; 3];
        assert_ne!(unsafe { wr_optics_shader_test(report.as_mut_ptr()) },0, "WARP shader render failed");
        eprintln!("Optical shader synthetic edge displacement: {} px; corner alpha {}; centre alpha {}",report[0],report[1],report[2]);
        assert!((6..=14).contains(&report[0]),"edge bend not visible or excessive: {report:?}");
        assert_eq!(report[1],0);
        assert_eq!(report[2],255);
    }
}
