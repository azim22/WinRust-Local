// Display-only compositor feasibility preview for dock and menu.
// Uses no screen DC, capture, GPU readback, DWM hook or private API.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <filesystem>
#include <fstream>
#include <vector>
using namespace winrt;
using namespace Windows::UI::Composition;
using namespace Windows::UI::Composition::Desktop;
using namespace Windows::Foundation::Numerics;
namespace abi = ABI::Windows::UI::Composition::Desktop;
static int phase=0;
static bool done=false;
static constexpr int BW=720,BH=420;
static constexpr wchar_t BgClass[]=L"WinRustNativeDockProofBackground", GlassClass[]=L"WinRustNativeDockProofGlass";
struct OwnWindow { HWND h{}; ~OwnWindow(){if(h)DestroyWindow(h);} };
static LRESULT CALLBACK bgProc(HWND h,UINT m,WPARAM w,LPARAM l) {
 if(m==WM_CLOSE){done=true;return 0;}
 if(m==WM_LBUTTONDOWN){phase=(phase+1)%3;InvalidateRect(h,nullptr,FALSE);return 0;}
 if(m==WM_PAINT){
  PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);
  RECT r{0,0,BW,BH};HBRUSH back=CreateSolidBrush(RGB(25,38,55));FillRect(dc,&r,back);DeleteObject(back);
  // Own synthetic diagonal stripes: a displaced line must visibly kink at the glass edge.
  HBRUSH stripe=CreateSolidBrush(phase==0?RGB(235,104,55):phase==1?RGB(75,225,160):RGB(115,155,250));
  HGDIOBJ old=SelectObject(dc,stripe);HGDIOBJ pen=SelectObject(dc,GetStockObject(NULL_PEN));
  for(int x=-BH+phase*20;x<BW+BH;x+=74){POINT p[]={{x,62},{x+24,62},{x+BH-62,BH},{x+BH-38,BH}};Polygon(dc,p,4);}
  SelectObject(dc,pen);SelectObject(dc,old);DeleteObject(stripe);
  SetTextColor(dc,RGB(245,245,245));SetBkMode(dc,TRANSPARENT);
  RECT label{16,8,BW-16,59};DrawTextW(dc,L"Native compositor proof | click background to change stripes\nUpper: dock - lower right: menu. Bent edges = real displacement.",-1,&label,DT_LEFT|DT_WORDBREAK|DT_NOPREFIX);
  EndPaint(h,&ps);return 0;
 }
 if(m==WM_ERASEBKGND)return 1;
 return DefWindowProcW(h,m,w,l);
}
static LRESULT CALLBACK glassProc(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==WM_NCHITTEST)return HTTRANSPARENT;
 if(m==WM_ERASEBKGND)return 1;
 if(m==WM_PAINT){PAINTSTRUCT ps{};BeginPaint(h,&ps);EndPaint(h,&ps);return 0;}
 return DefWindowProcW(h,m,w,l);
}
static void reg(HINSTANCE i,wchar_t const* n,WNDPROC p){WNDCLASSW c{};c.hInstance=i;c.lpszClassName=n;c.lpfnWndProc=p;c.hCursor=LoadCursorW(nullptr,IDC_ARROW);if(!RegisterClassW(&c))throw_last_error();}
struct Panel {
 DesktopWindowTarget target{nullptr};
 ContainerVisual root{nullptr},source{nullptr};
 CompositionVisualSurface surface{nullptr};
 std::vector<CompositionSurfaceBrush> brushes;
 Panel(Compositor const& c,HWND h,int w,int hh,int radius,int bend){
  BOOL enabled=TRUE;check_hresult(DwmSetWindowAttribute(h,DWMWA_USE_HOSTBACKDROPBRUSH,&enabled,sizeof(enabled)));
  auto interop=c.as<abi::ICompositorDesktopInterop>();
  check_hresult(interop->CreateDesktopWindowTarget(h,true,reinterpret_cast<abi::IDesktopWindowTarget**>(put_abi(target))));
  root=c.CreateContainerVisual();root.Size({float(w),float(hh)});
  source=c.CreateContainerVisual();source.Size({float(w),float(hh)});
  auto host=c.CreateSpriteVisual();host.Size({float(w),float(hh)});host.Brush(c.CreateHostBackdropBrush());
  source.Children().InsertAtTop(host);root.Children().InsertAtTop(source);
  surface=c.CreateVisualSurface();surface.SourceVisual(source);surface.SourceSize({float(w),float(hh)});
  // Shared compositor surface, no app-driven frame copies. Top/bottom bands use
  // different offsets: a real surrounding-image bend is observable, not a rim.
  auto band=[&](int top,int bottom,int dx,int dy){
   auto v=c.CreateSpriteVisual(); v.Size({float(w),float(hh)});
   auto clip=c.CreateInsetClip();clip.TopInset(float(top));clip.BottomInset(float(hh-bottom));
   v.Clip(clip);
   auto br=c.CreateSurfaceBrush(surface);br.Stretch(CompositionStretch::None);br.Offset({float(dx),float(dy)});
   v.Brush(br);brushes.push_back(br);root.Children().InsertAtTop(v);
  };
  int n=hh<100?12:22;
  band(0,n,bend,0);band(n,n*2,bend/2,0);band(hh-n*2,hh-n,-bend/2,0);band(hh-n,hh,-bend,0);
  auto tint=c.CreateSpriteVisual();tint.Size({float(w),float(hh)});tint.Brush(c.CreateColorBrush({35,235,245,255}));root.Children().InsertAtTop(tint);
  auto geometry=c.CreateRoundedRectangleGeometry();geometry.Size({float(w),float(hh)});geometry.CornerRadius({float(radius),float(radius)});
  root.Clip(c.CreateGeometricClip(geometry));target.Root(root);
 }
 ~Panel(){if(target)target.Root(nullptr);}
};
int wmain(int argc,wchar_t** argv) {
 if(argc!=2)return 2;
 std::filesystem::path outPath(argv[1]);if(std::filesystem::exists(outPath))return 3;std::ofstream out(outPath);if(!out)return 3;
 try{
  SetProcessDPIAware();init_apartment(apartment_type::single_threaded);
  DispatcherQueueOptions opt{sizeof(DispatcherQueueOptions),DQTYPE_THREAD_CURRENT,DQTAT_COM_STA};
  Windows::System::DispatcherQueueController queue{nullptr};
  check_hresult(CreateDispatcherQueueController(opt,reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(put_abi(queue))));
  auto inst=GetModuleHandleW(nullptr);reg(inst,BgClass,bgProc);reg(inst,GlassClass,glassProc);
  RECT work{};if(!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)||work.right-work.left<BW||work.bottom-work.top<BH)throw hresult_error(E_FAIL,L"Insufficient working area");
  int x=work.left+(work.right-work.left-BW)/2,y=work.top+(work.bottom-work.top-BH)/2;
  OwnWindow bg{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,BgClass,L"WinRust dock/menu optics - close to exit",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,x,y,BW+16,BH+40,nullptr,nullptr,inst,nullptr)};
  if(!bg.h)throw_last_error();POINT origin{};ClientToScreen(bg.h,&origin);
  auto make=[&](int px,int py,int w,int h){return CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,GlassClass,L"WinRust native glass proof",WS_POPUP,origin.x+px,origin.y+py,w,h,nullptr,nullptr,inst,nullptr);};
  OwnWindow dock{make(80,100,560,80)},menu{make(355,210,295,175)};if(!dock.h||!menu.h)throw_last_error();
  Compositor c;Panel p(c,dock.h,560,80,38,18),q(c,menu.h,295,175,24,22);
  ShowWindow(bg.h,SW_SHOWNORMAL);UpdateWindow(bg.h);
  SetWindowPos(dock.h,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
  SetWindowPos(menu.h,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
  out<<"COMPOSITION_GRAPH_CREATED; VISUAL_RESULT_UNVERIFIED\n";out.flush();
  ULONGLONG end=GetTickCount64()+120000;
  while(!done && GetTickCount64()<end){
   MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
   MsgWaitForMultipleObjects(0,nullptr,FALSE,500,QS_ALLINPUT);
  }
  out<<"EXIT_NORMAL\n";return 0;
 }catch(hresult_error const& e){out<<"HRESULT=0x"<<std::hex<<uint32_t(e.code())<<" "<<to_string(e.message())<<"\n";return 1;}
 catch(std::exception const& e){out<<"ERROR "<<e.what()<<"\n";return 1;}
}
