// Isolated WGC/HLSL proof. Default captures ONLY the synthetic HWND; --monitor-consented is a separate authorized test.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <string>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::UI::Composition;
using namespace winrt::Windows::UI::Composition::Desktop;
using namespace winrt::Windows::Foundation::Numerics;
namespace wgd=winrt::Windows::Graphics::DirectX::Direct3D11;
namespace abi=ABI::Windows::UI::Composition;
namespace ad=ABI::Windows::UI::Composition::Desktop;
constexpr int BW=640,BH=300,X=80,Y=72,W=480,H=156,PAD=32,CW=W+2*PAD,CH=H+2*PAD;
static int phase=0,patch=0;
static constexpr wchar_t SourceClass[]=L"WinRustGpuOpticsSynthetic",OutputClass[]=L"WinRustGpuOpticsOutput";
struct Window { HWND h{}; ~Window(){if(h)DestroyWindow(h);} };
struct ExcludeOwnOutput {
 HWND h{};explicit ExcludeOwnOutput(HWND own,bool enabled){
  if(!enabled)return;
  DWORD pid{};GetWindowThreadProcessId(own,&pid);wchar_t name[80]{};GetClassNameW(own,name,80);
  if(pid!=GetCurrentProcessId()||wcscmp(name,OutputClass)!=0)throw std::runtime_error("Not the owned output window");
  if(!SetWindowDisplayAffinity(own,WDA_EXCLUDEFROMCAPTURE))throw_last_error();
  h=own;
 }
 ~ExcludeOwnOutput(){if(h)SetWindowDisplayAffinity(h,WDA_NONE);}
};
struct Event { HANDLE h=CreateEventW(nullptr,FALSE,FALSE,nullptr); ~Event(){if(h)CloseHandle(h);} };
static void fill(HDC d,RECT r,COLORREF c){auto b=CreateSolidBrush(c);FillRect(d,&r,b);DeleteObject(b);}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==WM_ERASEBKGND)return 1;
 if(m==WM_PAINT){
  PAINTSTRUCT ps{};auto d=BeginPaint(h,&ps);
  wchar_t name[80]{};GetClassNameW(h,name,80);
  if(wcscmp(name,SourceClass)==0){
   fill(d,{0,0,BW/2,BH},phase?RGB(16,40,240):RGB(240,40,16));
   fill(d,{BW/2,0,BW,BH},phase?RGB(240,40,16):RGB(16,40,240));
   fill(d,{150,30,162,BH-30},RGB(12,240,12));
   fill(d,{8,8,24,24},patch?RGB(255,255,255):RGB(0,0,0));
  }
  EndPaint(h,&ps);return 0;
 }
 return DefWindowProcW(h,m,w,l);
}
static void reg(HINSTANCE i,const wchar_t*n){WNDCLASSW c{};c.hInstance=i;c.lpfnWndProc=proc;c.lpszClassName=n;if(!RegisterClassW(&c))throw_last_error();}
static void pump(){MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}}
static double cpu(HANDLE p){FILETIME c,e,k,u;if(!GetProcessTimes(p,&c,&e,&k,&u))return -1;ULARGE_INTEGER a{},b{};a.LowPart=k.dwLowDateTime;a.HighPart=k.dwHighDateTime;b.LowPart=u.dwLowDateTime;b.HighPart=u.dwHighDateTime;return (a.QuadPart+b.QuadPart)/10000.0;}
static com_ptr<ID3DBlob> compile(char const* text,char const* entry,char const* profile){
 com_ptr<ID3DBlob> b,err;auto hr=D3DCompile(text,strlen(text),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,b.put(),err.put());
 if(FAILED(hr)){if(err)throw std::runtime_error(std::string((char const*)err->GetBufferPointer(),err->GetBufferSize()));check_hresult(hr);}return b;
}
// Upsampling-free GPU crop, rounded signed-distance coverage, chromatic displacement
// near the rim, five-tap frosted transmission, subtle premultiplied specular rim.
// Uniform +/- shift modes calibrate the visible displacement independently.
static constexpr char shader[]=R"(
Texture2D scene : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Params:register(b0){float shift;float optical;float2 pad;}
struct VSOut{float4 pos:SV_Position;};
VSOut vs(uint id:SV_VertexID){VSOut o;float2 q=float2((id<<1)&2,id&2);o.pos=float4(q*float2(2,-2)+float2(-1,1),0,1);return o;}
float4 ps(VSOut input):SV_Target{
 float2 p=input.pos.xy;float2 halfsize=float2(240,78);
 float2 q=abs(p-halfsize)-halfsize+20;
 float sd=length(max(q,0))+min(max(q.x,q.y),0)-20;
 float cover=saturate(0.5-sd);
 float rim=exp(-max(0,-sd)/7);
 float2 bend=(p-halfsize)/halfsize*rim*22*optical;
 float2 coord=p+32+float2(shift,0)+bend;
 float2 uv=coord/float2(544,220);
 float2 texel=1/float2(544,220);
 float3 rgb=scene.Sample(linearClamp,uv).rgb*0.6;
 rgb+=(scene.Sample(linearClamp,uv+texel*float2(2,0)).rgb+scene.Sample(linearClamp,uv-texel*float2(2,0)).rgb+
 scene.Sample(linearClamp,uv+texel*float2(0,2)).rgb+scene.Sample(linearClamp,uv-texel*float2(0,2)).rgb)*0.1;
 rgb=lerp(rgb,1,0.14*rim*optical*(1-p.y/156));
 return float4(rgb*cover,cover);
})";
static constexpr char compare_shader[]=R"(
Texture2D<float4> before : register(t0);
Texture2D<float4> after : register(t1);
RWByteAddressBuffer flag : register(u0);
[numthreads(16,16,1)]
void cs(uint3 id:SV_DispatchThreadID){
 uint w,h;before.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
 if(any(before.Load(int3(id.xy,0))!=after.Load(int3(id.xy,0)))){uint old;flag.InterlockedOr(0,1,old);}
})";
struct Gpu {
 com_ptr<ID3D11Device> dev;com_ptr<ID3D11DeviceContext> ctx;
 com_ptr<IDXGISwapChain1> swap;
 com_ptr<ID3D11Texture2D> crop,nextCrop,verification,oneRow;
 com_ptr<ID3D11ShaderResourceView> srv,nextSrv;
 com_ptr<ID3D11ComputeShader> compare;
 com_ptr<ID3D11Buffer> flag,flagRead;
 com_ptr<ID3D11UnorderedAccessView> flagUav;
 com_ptr<ID3D11Fence> comparisonFence;com_ptr<ID3D11DeviceContext4> context4;
 Event fenceDone;UINT64 sequence=0;unsigned comparisons=0,equal=0;double comparisonWaitMs=0;
 com_ptr<ID3D11VertexShader> vs;com_ptr<ID3D11PixelShader> ps;
 com_ptr<ID3D11Buffer> cb;com_ptr<ID3D11SamplerState> sampler;
 com_ptr<ID3D11Query> disjoint,begin,end;
 wgd::IDirect3DDevice runtime{nullptr};
 bool pending=false,have=false;double lastGpuMs=-1;
 int sx=0,sy=0,sourceW=BW,sourceH=BH;
 Gpu(bool verify){
  check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put()));
  if(auto mt=dev.try_as<ID3D11Multithread>())mt->SetMultithreadProtected(TRUE);
  auto dx=dev.as<IDXGIDevice>();com_ptr<::IInspectable> rt;
  check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dx.get(),rt.put()));runtime=rt.as<wgd::IDirect3DDevice>();
  com_ptr<IDXGIAdapter> a;check_hresult(dx->GetAdapter(a.put()));
  com_ptr<IDXGIFactory2> f;check_hresult(a->GetParent(__uuidof(IDXGIFactory2),f.put_void()));
  DXGI_SWAP_CHAIN_DESC1 s{};s.Width=W;s.Height=H;s.Format=DXGI_FORMAT_B8G8R8A8_UNORM;s.SampleDesc.Count=1;
  s.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;s.BufferCount=2;s.Scaling=DXGI_SCALING_STRETCH;s.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;s.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
  check_hresult(f->CreateSwapChainForComposition(dev.get(),&s,nullptr,swap.put()));
  D3D11_TEXTURE2D_DESC t{};t.Width=CW;t.Height=CH;t.MipLevels=t.ArraySize=1;t.Format=s.Format;t.SampleDesc.Count=1;t.Usage=D3D11_USAGE_DEFAULT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  check_hresult(dev->CreateTexture2D(&t,nullptr,crop.put()));check_hresult(dev->CreateShaderResourceView(crop.get(),nullptr,srv.put()));
  check_hresult(dev->CreateTexture2D(&t,nullptr,nextCrop.put()));check_hresult(dev->CreateShaderResourceView(nextCrop.get(),nullptr,nextSrv.put()));
  auto cs=compile(compare_shader,"cs","cs_5_0");check_hresult(dev->CreateComputeShader(cs->GetBufferPointer(),cs->GetBufferSize(),nullptr,compare.put()));
  D3D11_BUFFER_DESC flagDesc{};flagDesc.ByteWidth=4;flagDesc.Usage=D3D11_USAGE_DEFAULT;flagDesc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;flagDesc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
  check_hresult(dev->CreateBuffer(&flagDesc,nullptr,flag.put()));
  D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};uv.Format=DXGI_FORMAT_R32_TYPELESS;uv.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;uv.Buffer.NumElements=1;uv.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
  check_hresult(dev->CreateUnorderedAccessView(flag.get(),&uv,flagUav.put()));
  flagDesc.Usage=D3D11_USAGE_STAGING;flagDesc.BindFlags=0;flagDesc.MiscFlags=0;flagDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  check_hresult(dev->CreateBuffer(&flagDesc,nullptr,flagRead.put()));
  auto d5=dev.as<ID3D11Device5>();context4=ctx.as<ID3D11DeviceContext4>();
  check_hresult(d5->CreateFence(0,D3D11_FENCE_FLAG_NONE,__uuidof(ID3D11Fence),comparisonFence.put_void()));
  if(!fenceDone.h)throw_last_error();
  // Only the consented synthetic QA variant retains its own rendered output for
  // a later numeric probe. The production shader path never has staging textures.
  if(verify){t.Width=W;t.Height=H;t.BindFlags=0;check_hresult(dev->CreateTexture2D(&t,nullptr,verification.put()));
   t.Height=1;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;check_hresult(dev->CreateTexture2D(&t,nullptr,oneRow.put()));}
  auto v=compile(shader,"vs","vs_5_0"),p=compile(shader,"ps","ps_5_0");
  check_hresult(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,vs.put()));
  check_hresult(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,ps.put()));
  D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  check_hresult(dev->CreateBuffer(&b,nullptr,cb.put()));
  D3D11_SAMPLER_DESC sp{};sp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sp.AddressU=sp.AddressV=sp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sp.MaxLOD=D3D11_FLOAT32_MAX;sp.ComparisonFunc=D3D11_COMPARISON_NEVER;
  check_hresult(dev->CreateSamplerState(&sp,sampler.put()));
  D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};check_hresult(dev->CreateQuery(&q,disjoint.put()));q.Query=D3D11_QUERY_TIMESTAMP;
  check_hresult(dev->CreateQuery(&q,begin.put()));check_hresult(dev->CreateQuery(&q,end.put()));
 }
 void pollGpu(){
  if(!pending)return;D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};UINT64 a{},b{};
  if(ctx->GetData(disjoint.get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK&&ctx->GetData(begin.get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK&&ctx->GetData(end.get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK){pending=false;if(!d.Disjoint&&d.Frequency&&b>=a)lastGpuMs=1000.0*(b-a)/d.Frequency;}
 }
 bool frame(Direct3D11CaptureFrame const& fr){
  auto access=fr.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
  com_ptr<ID3D11Texture2D> src;check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),src.put_void()));
  D3D11_TEXTURE2D_DESC t{};src->GetDesc(&t);
  if(sx<0||sy<0||t.Width<UINT(sx+X+W+PAD)||t.Height<UINT(sy+Y+H+PAD)||fr.ContentSize().Width!=sourceW||fr.ContentSize().Height!=sourceH)throw std::runtime_error("Synthetic capture size changed");
  D3D11_BOX box{UINT(sx+X-PAD),UINT(sy+Y-PAD),0,UINT(sx+X+W+PAD),UINT(sy+Y+H+PAD),1};
  ctx->CopySubresourceRegion(nextCrop.get(),0,0,0,0,src.get(),0,&box);
  if(have){
   // WGC monitor dirty reports can include unchanged pixels. Compare on GPU;
   // only a single boolean word crosses into CPU memory. Fence completion,
   // never timer polling. The proof waits for comparison; product will coalesce
   // asynchronously while the fence runs.
   auto start=std::chrono::steady_clock::now();++comparisons;
   UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(flagUav.get(),zero);
   ID3D11ShaderResourceView* inputs[2]={srv.get(),nextSrv.get()};auto u=flagUav.get();
   ctx->CSSetShader(compare.get(),nullptr,0);ctx->CSSetShaderResources(0,2,inputs);ctx->CSSetUnorderedAccessViews(0,1,&u,nullptr);
   ctx->Dispatch((CW+15)/16,(CH+15)/16,1);
   ID3D11ShaderResourceView* nil[2]={};ID3D11UnorderedAccessView* no=nullptr;
   ctx->CSSetShaderResources(0,2,nil);ctx->CSSetUnorderedAccessViews(0,1,&no,nullptr);ctx->CSSetShader(nullptr,nullptr,0);
   ctx->CopyResource(flagRead.get(),flag.get());check_hresult(context4->Signal(comparisonFence.get(),++sequence));
   check_hresult(comparisonFence->SetEventOnCompletion(sequence,fenceDone.h));ctx->Flush();
   if(WaitForSingleObject(fenceDone.h,250)!=WAIT_OBJECT_0)throw std::runtime_error("GPU comparison fence timeout");
   D3D11_MAPPED_SUBRESOURCE m{};check_hresult(ctx->Map(flagRead.get(),0,D3D11_MAP_READ,0,&m));
   UINT changed=*static_cast<UINT const*>(m.pData);ctx->Unmap(flagRead.get(),0);
   comparisonWaitMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
   if(!changed){++equal;return false;}
  }
  std::swap(crop,nextCrop);std::swap(srv,nextSrv);have=true;return true;
 }
 void draw(float shift,float optical){
  if(!have)return;
  pollGpu();bool measure=!pending;if(measure){ctx->Begin(disjoint.get());ctx->End(begin.get());}
  com_ptr<ID3D11Texture2D> back;check_hresult(swap->GetBuffer(0,__uuidof(ID3D11Texture2D),back.put_void()));
  com_ptr<ID3D11RenderTargetView> rtv;check_hresult(dev->CreateRenderTargetView(back.get(),nullptr,rtv.put()));
  auto render=rtv.get();ctx->OMSetRenderTargets(1,&render,nullptr);
  D3D11_VIEWPORT vp{0,0,float(W),float(H),0,1};ctx->RSSetViewports(1,&vp);
  float params[4]={shift,optical,0,0};ctx->UpdateSubresource(cb.get(),0,nullptr,params,0,0);
  auto c=cb.get();auto r=srv.get();auto s=sampler.get();
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->VSSetShader(vs.get(),nullptr,0);ctx->PSSetShader(ps.get(),nullptr,0);ctx->PSSetConstantBuffers(0,1,&c);ctx->PSSetShaderResources(0,1,&r);ctx->PSSetSamplers(0,1,&s);
  ctx->Draw(3,0);
  ID3D11ShaderResourceView* nil=nullptr;ctx->PSSetShaderResources(0,1,&nil);ctx->OMSetRenderTargets(0,nullptr,nullptr);
  if(measure){ctx->End(end.get());ctx->End(disjoint.get());pending=true;}
  if(verification)ctx->CopyResource(verification.get(),back.get());
  check_hresult(swap->Present(1,0));
 }
 std::array<COLORREF,W> numericRow(int y){
  if(!verification||y<0||y>=H)throw std::runtime_error("Synthetic verification unavailable");
  D3D11_BOX b{0,UINT(y),0,W,UINT(y+1),1};ctx->CopySubresourceRegion(oneRow.get(),0,0,0,0,verification.get(),0,&b);
  D3D11_MAPPED_SUBRESOURCE m{};check_hresult(ctx->Map(oneRow.get(),0,D3D11_MAP_READ,0,&m));
  std::array<COLORREF,W> values{};auto p=static_cast<unsigned char const*>(m.pData);
  for(int i=0;i<W;i++)values[i]=RGB(p[i*4+2],p[i*4+1],p[i*4]);
  ctx->Unmap(oneRow.get(),0);return values;
 }
};
struct Capture {
 Gpu& gpu;std::shared_ptr<Event> signal=std::make_shared<Event>();
 Direct3D11CaptureFramePool pool{nullptr};GraphicsCaptureSession session{nullptr};event_token token{};
 bool dirty=false;unsigned frames=0,skipped=0,presents=0;float shift=0,optical=0;
 Capture(Gpu& g,HWND own,bool monitor):gpu(g){
  DWORD pid{};GetWindowThreadProcessId(own,&pid);wchar_t name[80]{};GetClassNameW(own,name,80);
  if(pid!=GetCurrentProcessId()||wcscmp(name,SourceClass)!=0||!signal->h)throw std::runtime_error("Not the synthetic source");
  auto factory=get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();GraphicsCaptureItem item{nullptr};
  if(monitor){
   // The visible source owns the entire processed ROI. No images are read back
   // from the capture texture; only fixed synthetic numerical samples below.
   HMONITOR h=MonitorFromWindow(own,MONITOR_DEFAULTTONULL);
   MONITORINFO mi{sizeof(mi)};RECT r{};
   if(!h||!GetMonitorInfoW(h,&mi)||!GetWindowRect(own,&r))throw std::runtime_error("Fixture monitor unavailable");
   gpu.sx=r.left-mi.rcMonitor.left;gpu.sy=r.top-mi.rcMonitor.top;
   gpu.sourceW=mi.rcMonitor.right-mi.rcMonitor.left;gpu.sourceH=mi.rcMonitor.bottom-mi.rcMonitor.top;
   if(gpu.sx<0||gpu.sy<0||gpu.sx+BW>gpu.sourceW||gpu.sy+BH>gpu.sourceH)throw std::runtime_error("Fixture crosses monitor");
   check_hresult(factory->CreateForMonitor(h,guid_of<IGraphicsCaptureItem>(),put_abi(item)));
   if(item.Size().Width!=gpu.sourceW||item.Size().Height!=gpu.sourceH)throw std::runtime_error("Monitor coordinate mismatch");
  }else check_hresult(factory->CreateForWindow(own,guid_of<IGraphicsCaptureItem>(),put_abi(item)));
  pool=Direct3D11CaptureFramePool::CreateFreeThreaded(gpu.runtime,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,item.Size());
  session=pool.CreateCaptureSession(item);
  using winrt::Windows::Foundation::Metadata::ApiInformation;
  if(ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",L"IsCursorCaptureEnabled"))session.IsCursorCaptureEnabled(false);
  if(ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",L"DirtyRegionMode")){
   session.DirtyRegionMode(GraphicsCaptureDirtyRegionMode::ReportOnly);dirty=true;
  }
  // System capture indication remains untouched.
  token=pool.FrameArrived([s=signal](auto const&,auto const&){SetEvent(s->h);});
  session.StartCapture();
 }
 ~Capture(){try{if(pool)pool.FrameArrived(token);if(session)session.Close();if(pool)pool.Close();}catch(...){}}
 void drain(){
  Direct3D11CaptureFrame latest{nullptr};bool changed=!gpu.have;
  while(auto f=pool.TryGetNextFrame()){
   ++frames;if(!dirty)changed=true;
   else for(auto const& r:f.DirtyRegions())if(r.X<gpu.sx+X+W+PAD&&r.Y<gpu.sy+Y+H+PAD&&r.X+r.Width>gpu.sx+X-PAD&&r.Y+r.Height>gpu.sy+Y-PAD)changed=true;
   if(latest)latest.Close();latest=f;
  }
  if(!latest)return;
  if(changed){bool different=gpu.frame(latest);latest.Close();if(different){gpu.draw(shift,optical);++presents;}else ++skipped;}
  else {latest.Close();++skipped;}
 }
 void mode(float s,float o){shift=s;optical=o;if(gpu.have){gpu.draw(s,o);++presents;}}
 void wait(unsigned ms){
  auto stop=GetTickCount64()+ms;
  while(GetTickCount64()<stop){
   auto now=GetTickCount64();if(now>=stop)break;DWORD remain=DWORD(stop-now);
   auto r=MsgWaitForMultipleObjects(1,&signal->h,FALSE,remain,QS_ALLINPUT);
   if(r==WAIT_OBJECT_0)drain();else if(r==WAIT_OBJECT_0+1)pump();else if(r==WAIT_TIMEOUT)break;else throw_last_error();
  }
  gpu.pollGpu();
 }
};
static COLORREF pixel(HWND source,HWND output,int x,int y){
 POINT pt{x,y};HWND h=WindowFromPoint(pt);
 if(h!=source&&h!=output)throw std::runtime_error("Synthetic sample obscured");
 HDC screen=GetDC(nullptr);if(!screen)throw_last_error();
 HDC dc=CreateCompatibleDC(screen);HBITMAP bmp=CreateCompatibleBitmap(screen,1,1);
 if(!dc||!bmp){if(bmp)DeleteObject(bmp);if(dc)DeleteDC(dc);ReleaseDC(nullptr,screen);throw std::runtime_error("Sample buffer allocation failed");}
 auto prior=SelectObject(dc,bmp);BOOL ok=BitBlt(dc,0,0,1,1,screen,x,y,SRCCOPY|CAPTUREBLT);
 COLORREF c=ok?GetPixel(dc,0,0):CLR_INVALID;
 SelectObject(dc,prior);DeleteObject(bmp);DeleteDC(dc);ReleaseDC(nullptr,screen);
 if(c==CLR_INVALID)throw std::runtime_error("Own synthetic sample unavailable");return c;
}
static int contrast(COLORREF c){return int(GetRValue(c))-int(GetBValue(c));}
static int edge(HWND src,HWND dst,int x,int y,Gpu* verify){
 int sign=phase?-1:1;int left=sign*contrast(pixel(src,dst,x+120,y+Y-12)),right=sign*contrast(pixel(src,dst,x+520,y+Y-12));
 if(left<150||right>-150)throw std::runtime_error("Source reference mismatch");
 int e=-1,prev=0;std::array<COLORREF,W> row{};if(verify){for(int sx=200;sx<=440;sx+=2){POINT p{x+sx,y+Y+H/2};if(WindowFromPoint(p)!=dst)throw std::runtime_error("Own output obscured");}row=verify->numericRow(H/2);}
 for(int sx=200;sx<=440;sx+=2){int now=sign*contrast(verify?row[sx-X]:pixel(src,dst,x+sx,y+Y+H/2));if(sx==200&&now<80)throw std::runtime_error("Output left mismatch");if(sx==440&&now>-80)throw std::runtime_error("Output right mismatch");if(sx>200&&prev>0&&now<=0&&e<0)e=sx;prev=now;}
 if(e<0)throw std::runtime_error("No optical boundary");return e;
}
static int stripe(HWND src,HWND dst,int x,int y,Gpu* verify){
 std::array<COLORREF,W> row{};if(verify){for(int sx=138;sx<195;sx++){POINT p{x+sx,y+Y+3};if(WindowFromPoint(p)!=dst)throw std::runtime_error("Own output obscured");}row=verify->numericRow(3);}
 for(int sx=138;sx<195;sx++){
  auto c=verify?row[sx-X]:pixel(src,dst,x+sx,y+Y+3);
  if(int(GetGValue(c))-std::max(int(GetRValue(c)),int(GetBValue(c)))>60)return sx;
 }
 throw std::runtime_error("No green stripe at lens rim");
}
int wmain(int argc,wchar_t** argv){
 bool monitor=argc==3&&wcscmp(argv[2],L"--monitor-consented")==0;if(argc!=2&&!monitor)return 2;std::filesystem::path output(argv[1]);if(std::filesystem::exists(output))return 3;std::ofstream out(output);if(!out)return 3;
 try{
  SetProcessDPIAware();init_apartment(apartment_type::single_threaded);
  if(!GraphicsCaptureSession::IsSupported())throw std::runtime_error("WGC unsupported");
  DispatcherQueueOptions opt{sizeof(DispatcherQueueOptions),DQTYPE_THREAD_CURRENT,DQTAT_COM_STA};winrt::Windows::System::DispatcherQueueController queue{nullptr};
  check_hresult(CreateDispatcherQueueController(opt,reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(put_abi(queue))));
  const auto inst=GetModuleHandleW(nullptr);reg(inst,SourceClass);reg(inst,OutputClass);
  RECT work{};if(!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)||work.right-work.left<BW||work.bottom-work.top<BH)throw std::runtime_error("Insufficient synthetic fixture area");
  const int x=work.left+(work.right-work.left-BW)/2,y=work.top+(work.bottom-work.top-BH)/2;
  Window src{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,SourceClass,L"Synthetic GPU test source",WS_POPUP,x,y,BW,BH,nullptr,nullptr,inst,nullptr)};
  Window dst{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,OutputClass,L"GPU optical proof",WS_POPUP,x+X,y+Y,W,H,nullptr,nullptr,inst,nullptr)};
  if(!src.h||!dst.h)throw_last_error();
  Gpu gpu(monitor);
  Compositor compositor;DesktopWindowTarget target{nullptr};
  check_hresult(compositor.as<ad::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(dst.h,true,reinterpret_cast<ad::IDesktopWindowTarget**>(put_abi(target))));
  ICompositionSurface surface{nullptr};check_hresult(compositor.as<abi::ICompositorInterop>()->CreateCompositionSurfaceForSwapChain(gpu.swap.get(),reinterpret_cast<abi::ICompositionSurface**>(put_abi(surface))));
  auto root=compositor.CreateSpriteVisual();root.Size(float2{float(W),float(H)});root.Brush(compositor.CreateSurfaceBrush(surface));target.Root(root);
  ShowWindow(src.h,SW_SHOWNOACTIVATE);UpdateWindow(src.h);
  SetWindowPos(dst.h,HWND_TOPMOST,x+X,y+Y,W,H,SWP_NOACTIVATE|SWP_SHOWWINDOW);
  out<<"# source="<<(monitor?"authorized_monitor":"own_window")<<"\n";out<<"dirty_regions,mode,phase,crossing,frames,presents,shader_gpu_ms\n";
  std::array<double,3> means{};int stripeBase=0,stripeLens=0;
  {
   ExcludeOwnOutput exclude(dst.h,monitor);Capture cap(gpu,src.h,monitor);cap.wait(700);if(!gpu.have)throw std::runtime_error("No WGC frame");
   int mode=0;for(float shift:{0.0f,24.0f,-24.0f}){
    cap.mode(shift,0);
    for(int i=0;i<4;i++){
     phase=i%2;InvalidateRect(src.h,nullptr,FALSE);UpdateWindow(src.h);cap.wait(250);check_hresult(DwmFlush());
     int e=edge(src.h,dst.h,x,y,monitor?&gpu:nullptr);means[mode]+=e/4.0;out<<cap.dirty<<','<<shift<<','<<phase<<','<<e<<','<<cap.frames<<','<<cap.presents<<','<<gpu.lastGpuMs<<"\n";out.flush();
    }++mode;
   }
   cap.mode(0,0);cap.wait(250);check_hresult(DwmFlush());stripeBase=stripe(src.h,dst.h,x,y,monitor?&gpu:nullptr);
   cap.mode(0,1);cap.wait(250);check_hresult(DwmFlush());stripeLens=stripe(src.h,dst.h,x,y,monitor?&gpu:nullptr);
   out<<"# rim_stripe_unrefracted="<<stripeBase<<" refracted="<<stripeLens<<" shift="<<stripeLens-stripeBase<<"\n";
   // optical rim mode, still GPU-only
   // Observe unchanged input and a change deliberately outside the padded crop.
   cap.wait(350);auto n=cap.presents;auto f=cap.frames;auto compares=gpu.comparisons;auto equal=gpu.equal;auto wait=gpu.comparisonWaitMs;double c=cpu(GetCurrentProcess());auto start=GetTickCount64();
   cap.wait(2000);out<<"# idle_ms="<<GetTickCount64()-start<<" frames="<<cap.frames-f<<" presents="<<cap.presents-n<<" process_cpu_ms="<<cpu(GetCurrentProcess())-c<<" compares="<<gpu.comparisons-compares<<" equal="<<gpu.equal-equal<<" compare_wait_ms="<<gpu.comparisonWaitMs-wait<<"\n";
   n=cap.presents;f=cap.frames;for(int i=0;i<6;i++){patch^=1;RECT r{8,8,24,24};InvalidateRect(src.h,&r,FALSE);UpdateWindow(src.h);cap.wait(120);}
   out<<"# outside_roi_frames="<<cap.frames-f<<" presents="<<cap.presents-n<<" skipped="<<cap.skipped<<" dirty="<<cap.dirty<<"\n";
   cap.wait(150);out<<"# gpu_shader_ms="<<gpu.lastGpuMs<<" comparisons="<<gpu.comparisons<<" equal="<<gpu.equal<<" compare_wait_ms="<<gpu.comparisonWaitMs<<"\n";
   ShowWindow(dst.h,SW_HIDE); // capture session is closed immediately on leaving scope.
  }
  target.Root(nullptr);
  out<<"# base="<<means[0]<<" positive="<<means[1]<<" negative="<<means[2]<<"\n";
  return std::abs(means[0]-320)<8&&std::abs(means[1]-296)<8&&std::abs(means[2]-344)<8&&stripeLens-stripeBase>=4?0:4;
 }catch(hresult_error const&e){out<<"# HRESULT=0x"<<std::hex<<uint32_t(e.code())<<" "<<to_string(e.message())<<"\n";return 1;}
 catch(std::exception const&e){out<<"# ERROR "<<e.what()<<"\n";return 1;}
}
