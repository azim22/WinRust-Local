# Native live glass acceptance proof

Opt-in isolated Windows 11 diagnostic, not a product component and not an installer.
It creates two temporary **synthetic** windows. The foreground uses documented
WinRT DesktopWindowTarget + DWM host backdrop attribute + a rounded composition
visual. Its brush is set once. The underlying synthetic window flips red/blue
and contains a high contrast checker pattern; the sampler performs bounded
read-only measurements only within that fixture (no screenshots saved).
Success requires 11/11 live chromatic transitions and 12/12 reduced spatial
checker contrast. This is only a test of live compositor blur, **not** yet
proof of optical distortion, all docking geometries, inputs or production load.

Microsoft documentation:
- https://learn.microsoft.com/windows/win32/api/dwmapi/ne-dwmapi-dwmwindowattribute
- https://learn.microsoft.com/uwp/api/windows.ui.composition.compositor.createhostbackdropbrush
- https://github.com/microsoft/Windows.UI.Composition-Win32-Samples

Run locally with a unique CSV destination while no other windows cover the
test area. Exit 0 means the synthetic test thresholds passed; exit 4 means
the native layer did not satisfy live+blur; exit 1 is an invalid/failed probe.
Never interpret an HRESULT success alone as proof of working glass.
