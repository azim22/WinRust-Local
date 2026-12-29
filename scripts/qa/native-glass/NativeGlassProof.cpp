// Isolated opt-in diagnostic. Only synthetic windows and pixel samples; no installation.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <windows.graphics.effects.interop.h>
#include <d2d1effects.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Effects.h>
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
namespace awge=ABI::Windows::Graphics::Effects;
namespace wge=winrt::Windows::Graphics::Effects;
namespace wf=winrt::Windows::Foundation;
// Describe the documented affine effect directly; no Win2D package, screen
// capture, private interfaces, or pixel manipulation in the production path.
struct TranslateEffect : winrt::implements<TranslateEffect,wge::IGraphicsEffect,wge::IGraphicsEffectSource,awge::IGraphicsEffectD2D1Interop> {
    float shift;
    wge::IGraphicsEffectSource source{nullptr};
    hstring name=L"MoveBackdrop";
    TranslateEffect(float x,wge::IGraphicsEffectSource const& s):shift(x),source(s){}
    hstring Name(){return name;}
    void Name(hstring const& n){name=n;}
    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* out) noexcept override {if(!out)return E_POINTER;*out=CLSID_D2D12DAffineTransform;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR n,UINT* i,awge::GRAPHICS_EFFECT_PROPERTY_MAPPING* m) noexcept override {
        if(!n||!i||!m)return E_POINTER;
        *m=awge::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
        if(wcscmp(n,L"InterpolationMode")==0)*i=D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE;
        else if(wcscmp(n,L"BorderMode")==0)*i=D2D1_2DAFFINETRANSFORM_PROP_BORDER_MODE;
        else if(wcscmp(n,L"TransformMatrix")==0)*i=D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX;
        else if(wcscmp(n,L"Sharpness")==0)*i=D2D1_2DAFFINETRANSFORM_PROP_SHARPNESS;
        else return E_INVALIDARG;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* out) noexcept override {if(!out)return E_POINTER;*out=4;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetProperty(UINT i,ABI::Windows::Foundation::IPropertyValue** out) noexcept override {
        if(!out)return E_POINTER;*out=nullptr;
        try {
            wf::IInspectable value{nullptr};
            switch(i){
                case D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE: value=wf::PropertyValue::CreateUInt32(D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR);break;
                case D2D1_2DAFFINETRANSFORM_PROP_BORDER_MODE: value=wf::PropertyValue::CreateUInt32(D2D1_BORDER_MODE_HARD);break;
                case D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX: {const std::array<float,6> m{1,0,0,1,shift,0};value=wf::PropertyValue::CreateSingleArray(m);break;}
                case D2D1_2DAFFINETRANSFORM_PROP_SHARPNESS: value=wf::PropertyValue::CreateSingle(0.0f);break;
                default:return E_BOUNDS;
            }
            winrt::copy_to_abi(value.as<wf::IPropertyValue>(),*reinterpret_cast<void**>(out));return S_OK;
        }catch(...){return winrt::to_hresult();}
    }
    HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* out) noexcept override {if(!out)return E_POINTER;*out=1;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetSource(UINT i,awge::IGraphicsEffectSource** out) noexcept override {
        if(!out)return E_POINTER;*out=nullptr;if(i)return E_BOUNDS;
        try{winrt::copy_to_abi(source,*reinterpret_cast<void**>(out));return S_OK;}catch(...){return winrt::to_hresult();}
    }
};
static int phase=0;
static constexpr int BGW=640, BGH=300, OX=80, OY=72, OW=480, OH=156;
static constexpr wchar_t BgClass[]=L"WinRustGlassSyntheticBackdrop", GlassClass[]=L"WinRustGlassProof";
struct OwnWindow { HWND h{}; ~OwnWindow(){ if(h) DestroyWindow(h); } };
static LRESULT CALLBACK bgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if(m==WM_PAINT) {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps);
        RECT r{0,0,BGW/2,BGH}; auto b=CreateSolidBrush(phase?RGB(16,40,240):RGB(240,40,16)); FillRect(dc,&r,b); DeleteObject(b);
        RECT right{BGW/2,0,BGW,BGH}; auto reverse=CreateSolidBrush(phase?RGB(240,40,16):RGB(16,40,240));
        FillRect(dc,&right,reverse);DeleteObject(reverse);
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
    out<<"shift,phase,left_ref,right_ref,edge_x\n";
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
        std::array<double,3> means{};
        int mode=0;
        for(int shift : {0,40,-40}) {
            if(shift==0)root.Brush(compositor.CreateHostBackdropBrush());
            else {
                auto effect=winrt::make<TranslateEffect>(float(shift),CompositionEffectSourceParameter(L"Scene"));
                auto brush=compositor.CreateEffectFactory(effect).CreateBrush();
                brush.SetSourceParameter(L"Scene",compositor.CreateHostBackdropBrush());
                root.Brush(brush);
            }
            pump(250);
            for(int f=0;f<4;++f) {
                phase=f%2;InvalidateRect(bg.h,nullptr,FALSE);UpdateWindow(bg.h);pump(110);check_hresult(DwmFlush());
                auto left=sample(x+120,y+OY-12),right=sample(x+520,y+OY-12);
                auto expected=phase?RGB(16,40,240):RGB(240,40,16);
                auto opposite=phase?RGB(240,40,16):RGB(16,40,240);
                if(error(left,expected)>18||error(right,opposite)>18)throw hresult_error(E_FAIL,L"Synthetic reference obscured");
                int crossing=-1,previous=0;const int sign=phase?-1:1;
                for(int sx=200;sx<=440;sx+=2) {
                    int contrastAt=sign*contrast(sample(x+sx,y+OY+OH/2));
                    if(sx==200&&contrastAt<40)throw hresult_error(E_FAIL,L"Left edge has no live color");
                    if(sx==440&&contrastAt>-40)throw hresult_error(E_FAIL,L"Right edge has no live color");
                    if(sx>200&&previous>0&&contrastAt<=0&&crossing<0)crossing=sx;
                    previous=contrastAt;
                }
                if(crossing<0)throw hresult_error(E_FAIL,L"No chromatic boundary");
                out<<shift<<','<<phase<<','<<contrast(left)<<','<<contrast(right)<<','<<crossing<<'\n';out.flush();
                means[mode]+=crossing/4.0;
            }
            mode++;
        }
        out<<"# base="<<means[0]<<" positive="<<means[1]<<" negative="<<means[2]<<"\n";
        target.Root(nullptr);
        // Require opposite shifts of at least 24px while each source flips four times.
        return std::abs(means[1]-means[0])>=24 && std::abs(means[2]-means[0])>=24 && (means[1]-means[0])*(means[2]-means[0])<0?0:4;
    } catch(hresult_error const& e) {
        out<<"# HRESULT=0x"<<std::hex<<uint32_t(e.code())<<" "<<to_string(e.message())<<"\n";return 1;
    }catch(std::exception const& e){out<<"# ERROR "<<e.what()<<"\n";return 1;}
}
