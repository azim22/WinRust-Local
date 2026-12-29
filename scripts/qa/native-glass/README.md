# Native live glass: optical-shift experiment

This branch deliberately replaces the previous isolated blur diagnostic with a
separate affine-transform test. The earlier 2998b47 probe remains unchanged in
its own branch. The background is a synthetic two-colour field; it reverses
four times per condition. Sample the boundary with a host backdrop brush, then
apply a documented Direct2D 2D affine transform via the Windows compositor
effect graph (+40 and -40px). Success requires the two measured boundary shifts
to differ from the baseline by at least 24px in opposite directions while the
background colours still respond each time. It does not prove production
per-pixel refraction, an edge mask, or integrated dock performance.

No screen image is saved. Implementation uses documented
IGraphicsEffectD2D1Interop and CLSID_D2D12DAffineTransform only. See:
https://learn.microsoft.com/windows/win32/api/windows.graphics.effects.interop/nn-windows-graphics-effects-interop-igraphicseffectd2d1interop
https://learn.microsoft.com/windows/win32/direct2d/2d-affine-transform
