// Native Win32 interop for the Rust dock; opt-in only. No storage/network or pixel CPU map.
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
#include <vector>
#include <chrono>
#include <atomic>
#include <mutex>
#include <thread>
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

struct Event {HANDLE h;explicit Event(bool manual=false):h(CreateEventW(nullptr,manual,FALSE,nullptr)){}~Event(){if(h)CloseHandle(h);}};
static com_ptr<ID3DBlob> compile(char const* text,char const* entry,char const* profile){
 com_ptr<ID3DBlob> b,err;auto hr=D3DCompile(text,strlen(text),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,b.put(),err.put());
 if(FAILED(hr)){if(err)throw std::runtime_error(std::string((char const*)err->GetBufferPointer(),err->GetBufferSize()));check_hresult(hr);}return b;
}
static constexpr char shader[]=R"(
Texture2D scene : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Params:register(b0){float2 shape;float2 texSize;float2 offset;float radius;float clarity;}
struct VSOut{float4 pos:SV_Position;};
VSOut vs(uint id:SV_VertexID){VSOut o;float2 q=float2((id<<1)&2,id&2);o.pos=float4(q*float2(2,-2)+float2(-1,1),0,1);return o;}
float4 ps(VSOut input):SV_Target{
 float2 p=input.pos.xy;float2 halfsize=shape*.5;
 float2 q=abs(p-halfsize)-halfsize+radius;
 float sd=length(max(q,0))+min(max(q.x,q.y),0)-radius;
 float cover=saturate(.5-sd);
 // Broad, visible optical shoulder, separate from the narrow specular rim.
 // Bend remains bounded by the 32 px crop margin including the blur taps.
 float rim=exp(-max(0,-sd)/clamp(shape.y*.20,6,18));
 float strength=clamp(shape.y*.52,12,25)*(0.55+0.45*clarity);
 float2 bend=(p-halfsize)/max(halfsize,1)*rim*strength;
 float2 uv=(p+offset+bend)/texSize;
 float2 texel=(1+5*(1-clarity))/texSize;
 float3 rgb=scene.Sample(linearClamp,uv).rgb*.6;
 rgb+=(scene.Sample(linearClamp,uv+texel*float2(2,0)).rgb+scene.Sample(linearClamp,uv-texel*float2(2,0)).rgb+
 scene.Sample(linearClamp,uv+texel*float2(0,2)).rgb+scene.Sample(linearClamp,uv-texel*float2(0,2)).rgb)*.1;
 // Keep the rim subtle; the Rust foreground retains its proven specular mask.
 rgb=lerp(rgb,1,.07*exp(-max(0,-sd)/clamp(shape.y*.045,2.5,10))*(1-p.y/shape.y));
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
// The DWM compositor usually runs on the adapter that owns this monitor.
// A default high-performance D3D device can force a full-frame cross-adapter
// transfer on each WGC update, especially on hybrid laptops.
static com_ptr<IDXGIAdapter1> monitor_adapter(HMONITOR monitor) {
 com_ptr<IDXGIFactory1> factory;
 if(FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void())))return {};
 for(UINT ai=0;;++ai){
  com_ptr<IDXGIAdapter1> adapter;
  auto hr=factory->EnumAdapters1(ai,adapter.put());
  if(hr==DXGI_ERROR_NOT_FOUND)break;
  if(FAILED(hr))return {};
  DXGI_ADAPTER_DESC1 desc{};
  if(FAILED(adapter->GetDesc1(&desc))||(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))continue;
  for(UINT oi=0;;++oi){
   com_ptr<IDXGIOutput> output;
   hr=adapter->EnumOutputs(oi,output.put());
   if(hr==DXGI_ERROR_NOT_FOUND)break;
   if(FAILED(hr))break;
   DXGI_OUTPUT_DESC od{};
   if(SUCCEEDED(output->GetDesc(&od))&&od.AttachedToDesktop&&od.Monitor==monitor)return adapter;
  }
 }
 return {};
}
static uint64_t luid_bits(LUID value) {
 return (uint64_t(uint32_t(value.HighPart))<<32)|uint64_t(value.LowPart);
}
struct Gpu {
 com_ptr<ID3D11Device> dev;com_ptr<ID3D11DeviceContext> ctx;
 com_ptr<IDXGISwapChain1> swap;
 com_ptr<ID3D11Texture2D> crop,nextCrop;
 com_ptr<ID3D11ShaderResourceView> srv,nextSrv;
 com_ptr<ID3D11ComputeShader> compare;
 com_ptr<ID3D11Buffer> flag,flagRead;
 com_ptr<ID3D11UnorderedAccessView> flagUav;
 com_ptr<ID3D11Fence> comparisonFence;com_ptr<ID3D11DeviceContext4> context4;
 Event fenceDone;UINT64 sequence=0;
 com_ptr<ID3D11VertexShader> vs;com_ptr<ID3D11PixelShader> ps;
 com_ptr<ID3D11Buffer> cb;com_ptr<ID3D11SamplerState> sampler;

 wgd::IDirect3DDevice runtime{nullptr};
 bool have=false;
 const int w,h,cw,ch,rx,ry,offsetX,offsetY,sourceW,sourceH;
 uint64_t adapterLuid=0;bool monitorMatched=false;
 float radius,clarity;
 Gpu(int width,int height,RECT roi,RECT monitor,RECT dock,int r,int c,HMONITOR mon):
  w(width),h(height),cw(roi.right-roi.left),ch(roi.bottom-roi.top),
  rx(roi.left-monitor.left),ry(roi.top-monitor.top),
  offsetX(dock.left-roi.left),offsetY(dock.top-roi.top),
  sourceW(monitor.right-monitor.left),sourceH(monitor.bottom-monitor.top),
  radius(float(std::clamp(r,0,std::min(w,h)/2))),clarity(float(std::clamp(c,0,100))/100.0f) {
  auto preferred=monitor_adapter(mon);
  // No WARP fallback: a software device would defeat the purpose of this path.
  // Preserve the existing default hardware path if the output adapter cannot
  // be opened (remote/hybrid driver or display reconfiguration).
  HRESULT opened=E_FAIL;
  if(preferred){
   opened=D3D11CreateDevice(preferred.get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put());
   monitorMatched=SUCCEEDED(opened);
  }
  if(FAILED(opened)){
   dev=nullptr;ctx=nullptr;
   check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put()));
  }
  if(auto mt=dev.try_as<ID3D11Multithread>())mt->SetMultithreadProtected(TRUE);
  auto dx=dev.as<IDXGIDevice>();com_ptr<::IInspectable> rt;
  check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dx.get(),rt.put()));runtime=rt.as<wgd::IDirect3DDevice>();
  com_ptr<IDXGIAdapter> a;check_hresult(dx->GetAdapter(a.put()));
  DXGI_ADAPTER_DESC actual{};check_hresult(a->GetDesc(&actual));adapterLuid=luid_bits(actual.AdapterLuid);
  if(monitorMatched){DXGI_ADAPTER_DESC1 wanted{};monitorMatched=SUCCEEDED(preferred->GetDesc1(&wanted))&&luid_bits(wanted.AdapterLuid)==adapterLuid;}
  com_ptr<IDXGIFactory2> f;check_hresult(a->GetParent(__uuidof(IDXGIFactory2),f.put_void()));
  DXGI_SWAP_CHAIN_DESC1 s{};s.Width=w;s.Height=h;s.Format=DXGI_FORMAT_B8G8R8A8_UNORM;s.SampleDesc.Count=1;
  s.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;s.BufferCount=2;s.Scaling=DXGI_SCALING_STRETCH;s.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;s.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
  check_hresult(f->CreateSwapChainForComposition(dev.get(),&s,nullptr,swap.put()));
  D3D11_TEXTURE2D_DESC t{};t.Width=cw;t.Height=ch;t.MipLevels=t.ArraySize=1;t.Format=s.Format;t.SampleDesc.Count=1;t.Usage=D3D11_USAGE_DEFAULT;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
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
  auto v=compile(shader,"vs","vs_5_0"),p=compile(shader,"ps","ps_5_0");
  check_hresult(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,vs.put()));
  check_hresult(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,ps.put()));
  D3D11_BUFFER_DESC b{};b.ByteWidth=32;b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  check_hresult(dev->CreateBuffer(&b,nullptr,cb.put()));
  D3D11_SAMPLER_DESC sp{};sp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sp.AddressU=sp.AddressV=sp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sp.MaxLOD=D3D11_FLOAT32_MAX;sp.ComparisonFunc=D3D11_COMPARISON_NEVER;
  check_hresult(dev->CreateSamplerState(&sp,sampler.put()));
 }
 bool frame(Direct3D11CaptureFrame const& fr,HANDLE stop){
  auto access=fr.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
  com_ptr<ID3D11Texture2D> src;check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),src.put_void()));
  D3D11_TEXTURE2D_DESC t{};src->GetDesc(&t);
  if(rx<0||ry<0||t.Width<UINT(rx+cw)||t.Height<UINT(ry+ch)||fr.ContentSize().Width!=sourceW||fr.ContentSize().Height!=sourceH)throw std::runtime_error("Capture size changed");
  D3D11_BOX box{UINT(rx),UINT(ry),0,UINT(rx+cw),UINT(ry+ch),1};
  ctx->CopySubresourceRegion(nextCrop.get(),0,0,0,0,src.get(),0,&box);
  if(have){
   // WGC monitor dirty reports can include unchanged pixels. Compare on GPU;
   // only a single boolean word crosses into CPU memory. Fence completion,
   // never timer polling. Only the private GPU worker waits; the Rust UI does not.

   UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(flagUav.get(),zero);
   ID3D11ShaderResourceView* inputs[2]={srv.get(),nextSrv.get()};auto u=flagUav.get();
   ctx->CSSetShader(compare.get(),nullptr,0);ctx->CSSetShaderResources(0,2,inputs);ctx->CSSetUnorderedAccessViews(0,1,&u,nullptr);
   ctx->Dispatch((cw+15)/16,(ch+15)/16,1);
   ID3D11ShaderResourceView* nil[2]={};ID3D11UnorderedAccessView* no=nullptr;
   ctx->CSSetShaderResources(0,2,nil);ctx->CSSetUnorderedAccessViews(0,1,&no,nullptr);ctx->CSSetShader(nullptr,nullptr,0);
   ctx->CopyResource(flagRead.get(),flag.get());check_hresult(context4->Signal(comparisonFence.get(),++sequence));
   check_hresult(comparisonFence->SetEventOnCompletion(sequence,fenceDone.h));ctx->Flush();
   HANDLE waits[]={stop,fenceDone.h};auto result=WaitForMultipleObjects(2,waits,FALSE,250);if(result==WAIT_OBJECT_0)return false;if(result!=WAIT_OBJECT_0+1)throw std::runtime_error("GPU comparison fence timeout");
   D3D11_MAPPED_SUBRESOURCE m{};check_hresult(ctx->Map(flagRead.get(),0,D3D11_MAP_READ,0,&m));
   UINT changed=*static_cast<UINT const*>(m.pData);ctx->Unmap(flagRead.get(),0);

   if(!changed)return false;
  }
  std::swap(crop,nextCrop);std::swap(srv,nextSrv);have=true;return true;
 }
 void draw(){
  if(!have)return;

  com_ptr<ID3D11Texture2D> back;check_hresult(swap->GetBuffer(0,__uuidof(ID3D11Texture2D),back.put_void()));
  com_ptr<ID3D11RenderTargetView> rtv;check_hresult(dev->CreateRenderTargetView(back.get(),nullptr,rtv.put()));
  auto render=rtv.get();ctx->OMSetRenderTargets(1,&render,nullptr);
  D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
  float params[8]={float(w),float(h),float(cw),float(ch),float(offsetX),float(offsetY),radius,clarity};ctx->UpdateSubresource(cb.get(),0,nullptr,params,0,0);
  auto c=cb.get();auto r=srv.get();auto s=sampler.get();
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->VSSetShader(vs.get(),nullptr,0);ctx->PSSetShader(ps.get(),nullptr,0);ctx->PSSetConstantBuffers(0,1,&c);ctx->PSSetShaderResources(0,1,&r);ctx->PSSetSamplers(0,1,&s);
  ctx->Draw(3,0);
  ID3D11ShaderResourceView* nil=nullptr;ctx->PSSetShaderResources(0,1,&nil);ctx->OMSetRenderTargets(0,nullptr,nullptr);
  check_hresult(swap->Present(1,0));
 }
};

// Worker owns all capture/device context calls. The STA only receives a surface
// after a valid present. Multiple frame events coalesce while a fence is pending.
struct State {
 HWND owner{},companion{};RECT dock{};int radius{},clarity{};UINT notification{};
 Event stop{true},frame;std::atomic<int> status{0};std::atomic<bool> sourceClosed{false};
 std::mutex mutex;com_ptr<IDXGISwapChain1> published;
 std::atomic<uint64_t> input{0},compares{0},presents{0},skipped{0};
 std::atomic<uint64_t> adapterLuid{0};std::atomic<bool> monitorMatched{false};
 std::atomic<uint64_t> intervalTicks{0},cadenceChanges{0};std::atomic<bool> idleCadence{false};
 bool stopped() const {return WaitForSingleObject(stop.h,0)==WAIT_OBJECT_0;}
 bool visible() const {
  RECT actual{};return IsWindow(owner)&&IsWindowVisible(owner)&&!IsIconic(owner)&&
   IsWindow(companion)&&IsWindowVisible(companion)&&GetWindowRect(owner,&actual)&&EqualRect(&actual,&dock);
 }
 void notify(int v){if(stopped())return;status.store(v,std::memory_order_release);PostMessageW(companion,notification,0,0);}
};
struct Handle {std::shared_ptr<State> s;};
struct Session {
 Direct3D11CaptureFramePool pool{nullptr};GraphicsCaptureSession session{nullptr};GraphicsCaptureItem item{nullptr};event_token frameToken{},closedToken{};
 ~Session(){try{if(pool)pool.FrameArrived(frameToken);if(item)item.Closed(closedToken);if(session)session.Close();if(pool)pool.Close();}catch(...){}}
};
struct Apartment {Apartment(){init_apartment(apartment_type::multi_threaded);}~Apartment(){uninit_apartment();}};
// Limit compositor acquisition only while the *actual cropped pixels* stay
// unchanged. This does not sleep the renderer or redraw periodically: the OS
// still wakes the worker on frames, and a changed ROI immediately restores
// the session's original cadence. First motion at idle can wait up to ~33ms
// plus compositor scheduling. Unsupported controls retain the old behavior.
struct Cadence {
 using Clock=std::chrono::steady_clock;
 using Span=winrt::Windows::Foundation::TimeSpan;
 GraphicsCaptureSession session;State& state;
 Span base{},idleRate{};bool enabled=false,idle=false;
 Clock::time_point lastChange=Clock::now();
 Cadence(GraphicsCaptureSession const& s,State& st):session(s),state(st){
  using winrt::Windows::Foundation::Metadata::ApiInformation;
  if(!ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",L"MinUpdateInterval"))return;
  try{
   base=session.MinUpdateInterval();
   idleRate=std::max(base,Span{333333}); // 33.33 ms / about 30 Hz
   if(base.count()<0)return;
   state.intervalTicks.store(uint64_t(base.count()));
   enabled=idleRate>base;
  }catch(...){enabled=false;}
 }
 void switchTo(bool wantIdle) {
  if(!enabled||idle==wantIdle)return;
  try{
   session.MinUpdateInterval(wantIdle?idleRate:base);
   const auto actual=session.MinUpdateInterval();
   if(actual!=(wantIdle?idleRate:base))throw std::runtime_error("Capture cadence readback mismatch");
   idle=wantIdle;state.intervalTicks.store(uint64_t(actual.count()));state.idleCadence.store(idle);++state.cadenceChanges;
  }catch(...){
   // Optional adaptation must not leave a throttled moving scene. Restore
   // and verify the original interval, or let the caller fall back to native.
   enabled=false;
   // If the setter is unsupported and did not change the interval, the
   // getter confirms the original rate without issuing a second setter.
   if(session.MinUpdateInterval()!=base)session.MinUpdateInterval(base);
   if(session.MinUpdateInterval()!=base)throw std::runtime_error("Capture cadence restore failed");
   idle=false;state.intervalTicks.store(uint64_t(base.count()));state.idleCadence.store(false);
  }
 }
 void unchanged(){
  if(Clock::now()-lastChange>=std::chrono::milliseconds(350))switchTo(true);
 }
 void changed(){lastChange=Clock::now();switchTo(false);}
};

static void run(std::shared_ptr<State> s) noexcept {
 try {
  Apartment apartment;
  if(s->stopped())return;
  if(!s->visible()||!GraphicsCaptureSession::IsSupported())throw std::runtime_error("Unavailable dock");
  using winrt::Windows::Foundation::Metadata::ApiInformation;
  if(!ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",L"DirtyRegionMode"))throw std::runtime_error("Dirty region API unavailable");
  HMONITOR mon=MonitorFromRect(&s->dock,MONITOR_DEFAULTTONULL);MONITORINFO mi{sizeof(mi)};
  if(!mon||!GetMonitorInfoW(mon,&mi))throw std::runtime_error("No monitor");
  const RECT mr=mi.rcMonitor, r=s->dock;
  if(r.left<mr.left||r.top<mr.top||r.right>mr.right||r.bottom>mr.bottom)throw std::runtime_error("Dock not entirely on monitor");
  const int w=r.right-r.left,h=r.bottom-r.top;
  if(w<=0||h<=0||w>8192||h>512)throw std::runtime_error("Unsupported dock dimensions");
  constexpr int pad=32;RECT roi{std::max(mr.left,r.left-pad),std::max(mr.top,r.top-pad),std::min(mr.right,r.right+pad),std::min(mr.bottom,r.bottom+pad)};
  Gpu gpu(w,h,roi,mr,r,s->radius,s->clarity,mon);
  s->adapterLuid.store(gpu.adapterLuid);s->monitorMatched.store(gpu.monitorMatched);
  if(s->stopped())return;if(!s->visible())throw std::runtime_error("Dock moved or hidden");
  auto factory=get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();Session cap;
  check_hresult(factory->CreateForMonitor(mon,guid_of<IGraphicsCaptureItem>(),put_abi(cap.item)));
  auto size=cap.item.Size();if(size.Width!=gpu.sourceW||size.Height!=gpu.sourceH)throw std::runtime_error("Monitor dimensions changed");
  cap.pool=Direct3D11CaptureFramePool::CreateFreeThreaded(gpu.runtime,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,size);
  cap.session=cap.pool.CreateCaptureSession(cap.item);
  cap.session.DirtyRegionMode(GraphicsCaptureDirtyRegionMode::ReportOnly);
  if(ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",L"IsCursorCaptureEnabled"))cap.session.IsCursorCaptureEnabled(false);
  // System indication stays enabled. Never alter the border or protected content.
  cap.frameToken=cap.pool.FrameArrived([s](auto const&,auto const&){SetEvent(s->frame.h);});
  cap.closedToken=cap.item.Closed([s](auto const&,auto const&){s->sourceClosed.store(true);SetEvent(s->frame.h);});
  if(s->stopped())return;if(!s->visible())throw std::runtime_error("Dock moved or hidden");
  Cadence cadence(cap.session,*s);
  cap.session.StartCapture();
  bool ready=false;int64_t priorTime=0;HANDLE handles[]={s->stop.h,s->frame.h};
  while(!s->stopped()){
   auto wait=WaitForMultipleObjects(2,handles,FALSE,ready?INFINITE:1500);
   if(wait==WAIT_OBJECT_0)return;
   if(wait!=WAIT_OBJECT_0+1||s->sourceClosed.load()||!s->visible())throw std::runtime_error("Capture unavailable");
   Direct3D11CaptureFrame latest{nullptr};bool changed=!gpu.have;unsigned drained=0;
   while(auto f=cap.pool.TryGetNextFrame()){
    ++drained;++s->input;if(s->stopped())return;if(!s->visible())throw std::runtime_error("Dock moved or hidden");
    for(auto const& d:f.DirtyRegions())if(d.X<gpu.rx+gpu.cw&&d.Y<gpu.ry+gpu.ch&&d.X+d.Width>gpu.rx&&d.Y+d.Height>gpu.ry)changed=true;
    if(latest)latest.Close();latest=f;
    if(drained>=8)break; // avoid unbounded draining if producer outruns this worker
   }
   if(!latest)continue;
   auto now=latest.SystemRelativeTime().count();if(priorTime&&now-priorTime>500000)changed=true;priorTime=now;
   // If more than one frame arrived, reconcile the newest full ROI so lost
   // intermediary dirty metadata cannot hide a changed pixel.
   if(drained>1)changed=true;
   if(!changed){++s->skipped;latest.Close();cadence.unchanged();continue;}
   if(gpu.have)++s->compares;
   const bool different=gpu.frame(latest,s->stop.h);latest.Close();
   if(s->stopped())return;if(!s->visible())throw std::runtime_error("Dock moved or hidden");
   if(!different){++s->skipped;cadence.unchanged();continue;}
   cadence.changed();gpu.draw();++s->presents;
   if(!ready){
    {std::lock_guard lock(s->mutex);s->published=gpu.swap;}
    ready=true;s->notify(1);
   }
  }
 }catch(...){s->notify(-1);}
}
extern "C" void* wr_optics_start(HWND owner,HWND companion,const RECT* r,int radius,int clarity,UINT notification) noexcept {
 try {
  if(!r||!owner||!companion)return nullptr;
  DWORD a{},b{};GetWindowThreadProcessId(owner,&a);GetWindowThreadProcessId(companion,&b);
  if(a!=GetCurrentProcessId()||b!=a)return nullptr;
  auto s=std::make_shared<State>();s->owner=owner;s->companion=companion;s->dock=*r;s->radius=radius;s->clarity=clarity;s->notification=notification;
  if(!s->stop.h||!s->frame.h||!s->visible())return nullptr;
  auto h=std::make_unique<Handle>();h->s=s;
  std::thread(run,s).detach();return h.release();
 }catch(...){return nullptr;}
}
extern "C" int wr_optics_status(void* opaque) noexcept {return opaque?static_cast<Handle*>(opaque)->s->status.load(std::memory_order_acquire):-1;}
extern "C" int wr_optics_surface(void* opaque,void* compositorRaw,void** output) noexcept {
 try{
  if(!opaque||!compositorRaw||!output)return 0;*output=nullptr;
  auto s=static_cast<Handle*>(opaque)->s;com_ptr<IDXGISwapChain1> swap;
  {std::lock_guard lock(s->mutex);swap=s->published;}
  if(!swap||s->stopped())return 0;
  com_ptr<::IUnknown> raw;raw.copy_from(static_cast<::IUnknown*>(compositorRaw));
  auto ci=raw.as<abi::ICompositorInterop>();
  check_hresult(ci->CreateCompositionSurfaceForSwapChain(swap.get(),reinterpret_cast<abi::ICompositionSurface**>(output)));return 1;
 }catch(...){return 0;}
}
extern "C" void wr_optics_stats(void* opaque,uint64_t* out) noexcept {
 if(!opaque||!out)return;auto s=static_cast<Handle*>(opaque)->s;out[0]=s->input.load();out[1]=s->compares.load();out[2]=s->presents.load();out[3]=s->skipped.load();out[4]=s->adapterLuid.load();out[5]=s->monitorMatched.load()?1:0;out[6]=s->intervalTicks.load();out[7]=s->idleCadence.load()?1:0;out[8]=s->cadenceChanges.load();
}
extern "C" void wr_optics_stop(void* opaque) noexcept {
 if(!opaque)return;std::unique_ptr<Handle> h(static_cast<Handle*>(opaque));SetEvent(h->s->stop.h);
}

// QA only: render the exact shipped HLSL on WARP into a synthetic black/white
// texture. The Windows test runner needs no display, monitor capture or GPU.
// Production capture uses hardware only and never reads back screen pixels.
// The numeric outputs are the first bright row, corner alpha, centre alpha.
extern "C" int wr_optics_shader_test(uint32_t* out) noexcept {
 try {
  if(!out)return 0;
  constexpr UINT w=320,h=48,pad=32,cw=w+2*pad,ch=h+2*pad;
  com_ptr<ID3D11Device> dev;com_ptr<ID3D11DeviceContext> ctx;
  check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put()));
  std::vector<uint32_t> data(cw*ch);
  for(UINT y=0;y<ch;++y)for(UINT x=0;x<cw;++x)data[y*cw+x]=y<pad?0xff000000u:0xffffffffu;
  D3D11_TEXTURE2D_DESC in{};in.Width=cw;in.Height=ch;in.MipLevels=in.ArraySize=1;in.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
  in.SampleDesc.Count=1;in.Usage=D3D11_USAGE_DEFAULT;in.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA initial{data.data(),cw*4,0};
  com_ptr<ID3D11Texture2D> source;check_hresult(dev->CreateTexture2D(&in,&initial,source.put()));
  com_ptr<ID3D11ShaderResourceView> srv;check_hresult(dev->CreateShaderResourceView(source.get(),nullptr,srv.put()));
  D3D11_TEXTURE2D_DESC dst=in;dst.Width=w;dst.Height=h;dst.BindFlags=D3D11_BIND_RENDER_TARGET;
  com_ptr<ID3D11Texture2D> target;check_hresult(dev->CreateTexture2D(&dst,nullptr,target.put()));
  com_ptr<ID3D11RenderTargetView> rtv;check_hresult(dev->CreateRenderTargetView(target.get(),nullptr,rtv.put()));
  auto v=compile(shader,"vs","vs_5_0"),p=compile(shader,"ps","ps_5_0");
  com_ptr<ID3D11VertexShader> vs;com_ptr<ID3D11PixelShader> ps;
  check_hresult(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,vs.put()));
  check_hresult(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,ps.put()));
  D3D11_BUFFER_DESC b{};b.ByteWidth=32;b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  const float params[8]={float(w),float(h),float(cw),float(ch),float(pad),float(pad),24.f,.89f};
  D3D11_SUBRESOURCE_DATA bd{params,0,0};com_ptr<ID3D11Buffer> cb;
  check_hresult(dev->CreateBuffer(&b,&bd,cb.put()));
  D3D11_SAMPLER_DESC sp{};sp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sp.AddressU=sp.AddressV=sp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
  sp.MaxLOD=D3D11_FLOAT32_MAX;sp.ComparisonFunc=D3D11_COMPARISON_NEVER;
  com_ptr<ID3D11SamplerState> sampler;check_hresult(dev->CreateSamplerState(&sp,sampler.put()));
  auto t=rtv.get();auto c=cb.get();auto r=srv.get();auto samp=sampler.get();
  float clear[4]={};ctx->ClearRenderTargetView(t,clear);ctx->OMSetRenderTargets(1,&t,nullptr);
  D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->VSSetShader(vs.get(),nullptr,0);
  ctx->PSSetShader(ps.get(),nullptr,0);ctx->PSSetConstantBuffers(0,1,&c);ctx->PSSetShaderResources(0,1,&r);ctx->PSSetSamplers(0,1,&samp);
  ctx->Draw(3,0);ctx->OMSetRenderTargets(0,nullptr,nullptr);
  dst.BindFlags=0;dst.Usage=D3D11_USAGE_STAGING;dst.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  com_ptr<ID3D11Texture2D> read;check_hresult(dev->CreateTexture2D(&dst,nullptr,read.put()));ctx->CopyResource(read.get(),target.get());
  D3D11_MAPPED_SUBRESOURCE m{};check_hresult(ctx->Map(read.get(),0,D3D11_MAP_READ,0,&m));
  auto px=[&](UINT x,UINT y){return static_cast<uint8_t const*>(m.pData)+size_t(m.RowPitch)*y+4*x;};
  out[0]=h;for(UINT y=0;y<h/2;++y)if(px(w/2,y)[2]>=128){out[0]=y;break;}
  out[1]=px(0,0)[3];out[2]=px(w/2,h/2)[3];ctx->Unmap(read.get(),0);
  return 1;
 }catch(...){return 0;}
}
