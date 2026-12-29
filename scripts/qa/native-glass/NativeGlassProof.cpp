// Isolated opt-in diagnostic. Only synthetic windows and pixel samples; no installation.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <string>
using namespace winrt;
using namespace Windows::UI::Composition;
using namespace Windows::UI::Composition::Desktop;
using namespace Windows::Foundation::Numerics;
namespace abi = ABI::Windows::UI::Composition::Desktop;
static int phase=0;
static constexpr int BGW=640, BGH=300, OX=80, OY=72, OW=480, OH=156;
static constexpr wchar_t BgClass[]=L"WinRustGlassSyntheticBackdrop", GlassClass[]=L"WinRustGlassProof";
struct OwnWindow { HWND h{}; ~OwnWindow(){ if(h) DestroyWindow(h); } };
static LRESULT CALLBACK bgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if(m==WM_PAINT) {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps);
        RECT r{0,0,BGW/2,BGH}; auto b=CreateSolidBrush(phase?RGB(16,40,240):RGB(240,40,16)); FillRect(dc,&r,b); DeleteObject(b);
        for(int x=BGW/2;x<BGW;x+=8) {
            const bool white=((x-BGW/2)/8)%2 != 0; RECT s{x,0,x+8,BGH};
            FillRect(dc,&s,(HBRUSH)GetStockObject(white?WHITE_BRUSH:BLACK_BRUSH));
        }
        EndPaint(h,&ps); return 0;
    }
    if(m==WM_ERASEBKGND)return 1;
    return DefWindowProcW(h,m,w,l);
}
static LRESULT CALLBACK glassProc(HWND h,UINT m,WPARAM w,LPARAM l) {
    if(m==WM_ERASEBKGND)return 1;
    if(m==WM_PAINT){PAINTSTRUCT ps{};BeginPaint(h,&ps);EndPaint(h,&ps);return 0;}
    return DefWindowProcW(h,m,w,l);
}
static void pump(unsigned ms) {
    ULONGLONG stop=GetTickCount64()+ms;
    do {
        MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
        MsgWaitForMultipleObjects(0,nullptr,FALSE,10,QS_ALLINPUT);
    }while(GetTickCount64()<stop);
}
static COLORREF sample(int x,int y) {
    HDC screen=GetDC(nullptr); if(!screen)throw hresult_error(E_FAIL);
    HDC dc=CreateCompatibleDC(screen); HBITMAP bmp=CreateCompatibleBitmap(screen,1,1);
    if(!dc || !bmp){if(bmp)DeleteObject(bmp); if(dc)DeleteDC(dc);ReleaseDC(nullptr,screen);throw hresult_error(E_FAIL);}
    HGDIOBJ prior=SelectObject(dc,bmp);
    const BOOL ok=BitBlt(dc,0,0,1,1,screen,x,y,SRCCOPY|CAPTUREBLT);
    const COLORREF c=ok?GetPixel(dc,0,0):CLR_INVALID;
    SelectObject(dc,prior);DeleteObject(bmp);DeleteDC(dc);ReleaseDC(nullptr,screen);
    if(c==CLR_INVALID)throw hresult_error(E_FAIL);return c;
}
static int contrast(COLORREF c){return int(GetRValue(c))-int(GetBValue(c));}
static int luminance(COLORREF c){return (GetRValue(c)+GetGValue(c)+GetBValue(c))/3;}
static int error(COLORREF a,COLORREF b){return abs(int(GetRValue(a))-int(GetRValue(b)))+abs(int(GetGValue(a))-int(GetGValue(b)))+abs(int(GetBValue(a))-int(GetBValue(b)));}
static void reg(HINSTANCE inst,const wchar_t* name,WNDPROC proc) {
    WNDCLASSW wc{};wc.hInstance=inst;wc.lpszClassName=name;wc.lpfnWndProc=proc;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc))throw_last_error();
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 2;
    const std::filesystem::path output(argv[1]); if(std::filesystem::exists(output))return 3; std::ofstream out{output,std::ios::out};
    if(!out)return 3;
    out<<"frame,ref_r,ref_b,glass_r,glass_b,ref_checker_span,glass_checker_span\n";
    try {
        SetProcessDPIAware();
        init_apartment(apartment_type::single_threaded);
        DispatcherQueueOptions opt{sizeof(DispatcherQueueOptions),DQTYPE_THREAD_CURRENT,DQTAT_COM_STA};
        Windows::System::DispatcherQueueController queue{nullptr};
        check_hresult(CreateDispatcherQueueController(opt,reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(put_abi(queue))));
        const HINSTANCE inst=GetModuleHandleW(nullptr);reg(inst,BgClass,bgProc);reg(inst,GlassClass,glassProc);
        RECT work{}; if(!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)||work.right-work.left<BGW||work.bottom-work.top<BGH)throw hresult_error(E_FAIL,L"Insufficient visible working area");
        const int x=work.left+(work.right-work.left-BGW)/2, y=work.top+(work.bottom-work.top-BGH)/2;
        OwnWindow bg{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,BgClass,L"Synthetic backdrop",WS_POPUP,x,y,BGW,BGH,nullptr,nullptr,inst,nullptr)};
        OwnWindow glass{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,GlassClass,L"Native live glass proof",WS_POPUP,x+OX,y+OY,OW,OH,nullptr,nullptr,inst,nullptr)};
        if(!bg.h||!glass.h)throw_last_error();
        BOOL enabled=TRUE;
        check_hresult(DwmSetWindowAttribute(glass.h,DWMWA_USE_HOSTBACKDROPBRUSH,&enabled,sizeof(enabled)));
        Compositor compositor;
        auto interop=compositor.as<abi::ICompositorDesktopInterop>();
        DesktopWindowTarget target{nullptr};
        check_hresult(interop->CreateDesktopWindowTarget(glass.h,true,reinterpret_cast<abi::IDesktopWindowTarget**>(put_abi(target))));
        auto root=compositor.CreateSpriteVisual();root.Size(float2{float(OW),float(OH)});
        root.Brush(compositor.CreateHostBackdropBrush());
        auto rounded=compositor.CreateRoundedRectangleGeometry();rounded.Size(float2{float(OW),float(OH)});rounded.CornerRadius(float2{20,20});
        root.Clip(compositor.CreateGeometricClip(rounded));
        target.Root(root); // one visual submission; no source frame loops or screenshot input.
        ShowWindow(bg.h,SW_SHOWNOACTIVATE);UpdateWindow(bg.h);
        SetWindowPos(glass.h,HWND_TOPMOST,x+OX,y+OY,OW,OH,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        pump(800);
        int changes=0, blurred=0, prior=0;
        for(int f=0;f<12;++f) {
            phase=f%2;InvalidateRect(bg.h,nullptr,FALSE);UpdateWindow(bg.h);pump(110);check_hresult(DwmFlush());
            const COLORREF expected=phase?RGB(16,40,240):RGB(240,40,16);
            const COLORREF ref=sample(x+160,y+OY-12);
            if(error(ref,expected)>18)throw hresult_error(E_FAIL,L"Synthetic reference obscured or stale");
            if(!IsWindowVisible(glass.h))throw hresult_error(E_FAIL,L"Glass window disappeared");
            const COLORREF px=sample(x+160,y+OY+OH/2);
            int rmin=255,rmax=0,gmin=255,gmax=0;
            for(int i=0;i<16;i++) {
                int sx=x+BGW/2+32+i*8+4;
                int rv=luminance(sample(sx,y+OY-12)),gv=luminance(sample(sx,y+OY+OH/2));
                rmin=std::min(rmin,rv);rmax=std::max(rmax,rv);gmin=std::min(gmin,gv);gmax=std::max(gmax,gv);
            }
            int rspan=rmax-rmin,gspan=gmax-gmin;
            if(rspan<200)throw hresult_error(E_FAIL,L"Checker reference obscured");
            if(gspan<rspan*0.65)blurred++;
            int actual=contrast(px);
            if(f && (phase?prior-actual:actual-prior)>15)changes++;
            prior=actual;
            out<<f<<','<<int(GetRValue(ref))<<','<<int(GetBValue(ref))<<','<<int(GetRValue(px))<<','<<int(GetBValue(px))<<','<<rspan<<','<<gspan<<'\n';out.flush();
        }
        out<<"# transitions="<<changes<<"/11 blurred="<<blurred<<"/12\n";
        target.Root(nullptr);
        // Must respond every time AND reduce spatial contrast, not simply show transparent pixels.
        return changes==11 && blurred==12?0:4;
    } catch(hresult_error const& e) {
        out<<"# HRESULT=0x"<<std::hex<<uint32_t(e.code())<<" "<<to_string(e.message())<<"\n";return 1;
    }catch(std::exception const& e){out<<"# ERROR "<<e.what()<<"\n";return 1;}
}

