//! Reference-counted capture exclusion for our own windows.
use super::*;

/// Own-window display affinity lease shared by legacy one-shot captures and
/// the opt-in GPU companion. Restore the initial affinity only after the final
/// lease; a flyout capture must not undo the dock's active exclusion.
static AFFINITIES: std::sync::LazyLock<Mutex<HashMap<isize,(u32,u32)>>> = std::sync::LazyLock::new(|| Mutex::new(HashMap::new()));
pub(super) struct AffinityGuard(isize);
impl AffinityGuard {
    pub(super) unsafe fn new(hwnd: HWND) -> Option<Self> {
        let id=hwnd as isize;
        let mut map=AFFINITIES.lock().unwrap_or_else(|e|e.into_inner());
        if let Some((count,_))=map.get_mut(&id) { *count+=1; return Some(Self(id)); }
        let mut prior=0u32;
        GetWindowDisplayAffinity(hwnd,&mut prior);
        if SetWindowDisplayAffinity(hwnd,WDA_EXCLUDEFROMCAPTURE)==0 { return None; }
        map.insert(id,(1,prior));
        Some(Self(id))
    }
}
impl Drop for AffinityGuard {
    fn drop(&mut self) {
        let mut map=AFFINITIES.lock().unwrap_or_else(|e|e.into_inner());
        if let Some((count,prior))=map.get_mut(&self.0) {
            *count-=1;
            if *count==0 {
                let prior=*prior;
                map.remove(&self.0);
                unsafe { if IsWindow(self.0 as HWND)!=0 { SetWindowDisplayAffinity(self.0 as HWND,prior); } }
            }
        }
    }
}
