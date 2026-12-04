#include <windows.h>
#include <winioctl.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <cstring>
#include <cwchar>
#include <cmath>
#include <stdexcept>
#include <memory>
#include <utility>
#include "../uapi.h"
using Microsoft::WRL::ComPtr;
static HANDLE StopEvent;
static SERVICE_STATUS_HANDLE StatusHandle;
static SERVICE_STATUS ServiceStatus={SERVICE_WIN32_OWN_PROCESS,SERVICE_START_PENDING,SERVICE_ACCEPT_STOP|SERVICE_ACCEPT_SHUTDOWN};
static void Check(HRESULT hr) {if(FAILED(hr)){throw std::runtime_error("GPU failure");}}
class FrameBytes {
    unsigned char* Data=nullptr;
    size_t Capacity=0;
public:
    ~FrameBytes() {Reset();}
    bool Ensure(size_t size) {
        if(size<=Capacity)return true;
        auto* next=static_cast<unsigned char*>(VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!next)return false;
        Reset();Data=next;Capacity=size;return true;
    }
    void Reset() {if(Data)VirtualFree(Data,0,MEM_RELEASE);Data=nullptr;Capacity=0;}
    unsigned char* data() const {return Data;}
    size_t capacity() const {return Capacity;}
};
static const char Shader[]=R"(
#if RAW_BUFFER == 2
Buffer<uint> lane0:register(t0);
Buffer<uint> lane1:register(t1);
#else
Buffer<uint4> lane0:register(t0);
Buffer<uint4> lane1:register(t1);
#endif
Texture2D<float4> colors:register(t2);
cbuffer Params:register(b0) {uint width,height,yuy2,zoom;float4 gains;float4 crop;uint4 source;}
float4 vertex(uint id:SV_VertexID):SV_Position {
    float2 p[3]={float2(-1,1),float2(3,1),float2(-1,-3)};return float4(p[id],0,1);
}
uint byteAt(int x,int y) {
#if RAW_BUFFER == 2
    uint packed=(x&256)!=0?lane1.Load((x>>2)+y*1280):lane0.Load((x>>2)+y*1280);
    return (packed>>((x&3)*8))&255;
#else
    uint4 packed=((x+y*5120)&256)!=0?lane1.Load((x>>2)+y*1280):lane0.Load((x>>2)+y*1280);
    return packed[x&3];
#endif
}
float rawAt(int2 p) {
    p=clamp(p,int2(0,0),int2(source.xy)-1);int g=(p.x>>2)*5;
    uint value=byteAt(g+(p.x&3),p.y)*4+((byteAt(g+4,p.y)>>((p.x&3)*2))&3);
    return max(float(value)-64.0,0.0)/959.0;
}
float3 colorAt(int2 outp) {
    int2 p=int2(crop.xy+(float2(outp)+0.5)*crop.zw);
    float c=rawAt(p),l=rawAt(p+int2(-1,0)),r=rawAt(p+int2(1,0));
    float u=rawAt(p+int2(0,-1)),d=rawAt(p+int2(0,1));
    float3 rgb;
    if(((p.x|p.y)&1)==0)rgb=float3(c,(l+r+u+d)*0.25,(rawAt(p+int2(-1,-1))+rawAt(p+int2(1,-1))+rawAt(p+int2(-1,1))+rawAt(p+int2(1,1)))*0.25);
    else if((p.x&p.y&1)!=0)rgb=float3((rawAt(p+int2(-1,-1))+rawAt(p+int2(1,-1))+rawAt(p+int2(-1,1))+rawAt(p+int2(1,1)))*0.25,(l+r+u+d)*0.25,c);
    else if((p.y&1)==0)rgb=float3((l+r)*0.5,c,(u+d)*0.5);
    else rgb=float3((u+d)*0.5,c,(l+r)*0.5);
    if(source.z)rgb=rgb.bgr;
    return pow(saturate(rgb*gains.rgb),1.0/2.2);
}
float luma(float3 rgb) {return (16.0+219.0*dot(rgb,float3(0.299,0.587,0.114)))/255.0;}
float2 uv(float3 rgb) {return (128.0+224.0*float2(dot(rgb,float3(-0.168736,-0.331264,0.5)),dot(rgb,float3(0.5,-0.418688,-0.081312))))/255.0;}
float4 demosaic(float4 pos:SV_Position):SV_Target {return float4(colorAt(int2(pos.xy)),1);}
float3 colorLoad(int2 p) {return colors.Load(int3(p,0)).rgb;}
float4 pixel(float4 pos:SV_Position):SV_Target {
    int2 p=int2(pos.xy);
    if(yuy2) {
        p.x*=2;float3 a=colorLoad(p),b=colorLoad(p+int2(1,0));float2 c=uv((a+b)*0.5);return float4(luma(a),c.x,luma(b),c.y);
    }
    p.x*=4;
    if(p.y<int(height))return float4(luma(colorLoad(p)),luma(colorLoad(p+int2(1,0))),luma(colorLoad(p+int2(2,0))),luma(colorLoad(p+int2(3,0))));
    p.y=(p.y-int(height))*2;
    float2 a=uv((colorLoad(p)+colorLoad(p+int2(1,0))+colorLoad(p+int2(0,1))+colorLoad(p+int2(1,1)))*0.25);
    float2 b=uv((colorLoad(p+int2(2,0))+colorLoad(p+int2(3,0))+colorLoad(p+int2(2,1))+colorLoad(p+int2(3,1)))*0.25);
    return float4(a,b);
}
)";
class Renderer {
    ComPtr<ID3D11Device> Device;
    ComPtr<ID3D11DeviceContext> Context;
    ComPtr<ID3D11Texture2D> Color,Output,Staging;
    ComPtr<ID3D11Buffer> RawBuffer[2];
    ComPtr<ID3D11ShaderResourceView> View[2];
    ComPtr<ID3D11ShaderResourceView> AlternateView[2];
    ComPtr<ID3D11ShaderResourceView> ColorView;
    ComPtr<ID3D11RenderTargetView> ColorTarget,Target;
    ComPtr<ID3D11VertexShader> Vs;
    ComPtr<ID3D11PixelShader> Demosaic,Ps;
    ComPtr<ID3D11PixelShader> AlternateDemosaic;
    ComPtr<ID3D11Buffer> Constants;
    ULONG Width=0,Height=0,Yuy2=0;
    struct SurfaceSet {
        ComPtr<ID3D11Texture2D> Color,Output,Staging;
        ComPtr<ID3D11ShaderResourceView> ColorView;
        ComPtr<ID3D11RenderTargetView> ColorTarget,Target;
        ULONG Width=0,Height=0,Yuy2=0;
    } Alternate;
    QCAM_GPU_RAW UploadedFrame{};UINT UploadedTop=0,UploadedBottom=0;
    void SwapSurface() {
        Color.Swap(Alternate.Color);Output.Swap(Alternate.Output);Staging.Swap(Alternate.Staging);
        ColorView.Swap(Alternate.ColorView);ColorTarget.Swap(Alternate.ColorTarget);Target.Swap(Alternate.Target);
        std::swap(Width,Alternate.Width);std::swap(Height,Alternate.Height);std::swap(Yuy2,Alternate.Yuy2);
    }
public:
    Renderer() {
        ComPtr<IDXGIFactory1> factory;Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter1> adapter;
        for(UINT i=0;;i++) {
            ComPtr<IDXGIAdapter1> a;if(factory->EnumAdapters1(i,&a)==DXGI_ERROR_NOT_FOUND)break;
            DXGI_ADAPTER_DESC1 d{};Check(a->GetDesc1(&d));
            if(!(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)&&wcsstr(d.Description,L"Adreno")){adapter=a;break;}
        }
        if(!adapter)throw std::runtime_error("Adreno unavailable");
        D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_1,D3D_FEATURE_LEVEL_10_0},level;
        Check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,levels,3,D3D11_SDK_VERSION,&Device,&level,&Context));

        for(unsigned i=0;i<2;i++) {
            {
                D3D11_BUFFER_DESC input{};input.ByteWidth=QCAM_FRAME_BYTES;input.Usage=D3D11_USAGE_DYNAMIC;
                input.BindFlags=D3D11_BIND_SHADER_RESOURCE;input.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
                Check(Device->CreateBuffer(&input,nullptr,&RawBuffer[i]));
                D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.Format=DXGI_FORMAT_R32_UINT;
                view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;view.Buffer.NumElements=QCAM_FRAME_BYTES/4;
                Check(Device->CreateShaderResourceView(RawBuffer[i].Get(),&view,&View[i]));
                {
                    view.Format=DXGI_FORMAT_R8G8B8A8_UINT;
                    Check(Device->CreateShaderResourceView(RawBuffer[i].Get(),&view,&AlternateView[i]));
                }
            }
        }

        ComPtr<ID3DBlob> vs,ps,demosaic;
        D3D_SHADER_MACRO macros[]={{"RAW_BUFFER","2"},{nullptr,nullptr}};
        Check(D3DCompile(Shader,sizeof(Shader)-1,nullptr,macros,nullptr,"vertex","vs_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,nullptr));
        HRESULT hr=D3DCompile(Shader,sizeof(Shader)-1,nullptr,macros,nullptr,"pixel","ps_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,nullptr);
        Check(hr);
        hr=D3DCompile(Shader,sizeof(Shader)-1,nullptr,macros,nullptr,"demosaic","ps_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&demosaic,nullptr);
        Check(hr);
        Check(Device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&Vs));
        Check(Device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&Ps));
        Check(Device->CreatePixelShader(demosaic->GetBufferPointer(),demosaic->GetBufferSize(),nullptr,&Demosaic));
        {
            D3D_SHADER_MACRO alternateMacros[]={{"RAW_BUFFER","1"},{nullptr,nullptr}};
            ComPtr<ID3DBlob> alternate;
            hr=D3DCompile(Shader,sizeof(Shader)-1,nullptr,alternateMacros,nullptr,"demosaic","ps_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&alternate,nullptr);
            Check(hr);
            Check(Device->CreatePixelShader(alternate->GetBufferPointer(),alternate->GetBufferSize(),nullptr,&AlternateDemosaic));
        }
        D3D11_BUFFER_DESC b{};b.ByteWidth=64;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;Check(Device->CreateBuffer(&b,nullptr,&Constants));
    }
    void Render(const QCAM_GPU_JOB& job,unsigned char* bytes,size_t capacity) {
        if(job.Size!=sizeof(job)||job.Abi!=QCAM_ABI||job.Reserved||job.Frame.Size!=sizeof(job.Frame)||job.Frame.Abi!=QCAM_ABI||
           !job.Frame.Width||!job.Frame.Height||job.Frame.Width>QCAM_WIDTH||job.Frame.Height>QCAM_HEIGHT||job.Frame.Width%64||job.Frame.Height%2||job.Frame.Bayer>1||job.Frame.Reserved||job.Frame.Stride!=QCAM_STRIDE||job.Frame.Bytes!=QCAM_FRAME_BYTES||
           !job.Frame.Time.Sof||job.Frame.Time.Sof>job.Frame.Time.Eof||job.Yuy2>1||!CamVideoDimensionsSupported(job.Width,job.Height)||
           job.Width%4||job.Bytes!=job.Width*job.Height*(job.Yuy2?2u:3u)/(job.Yuy2?1u:2u)||!bytes||capacity<job.Bytes)throw std::runtime_error("frame ABI");
        if(Width!=job.Width||Height!=job.Height||Yuy2!=job.Yuy2) {
            ID3D11ShaderResourceView* empty[3]={};Context->PSSetShaderResources(0,3,empty);
            Context->OMSetRenderTargets(0,nullptr,nullptr);SwapSurface();
            if(Width!=job.Width||Height!=job.Height||Yuy2!=job.Yuy2) {
            Target.Reset();Output.Reset();Staging.Reset();ColorView.Reset();ColorTarget.Reset();Color.Reset();
            D3D11_TEXTURE2D_DESC color{};color.Width=job.Width;color.Height=job.Height;color.MipLevels=1;color.ArraySize=1;
            color.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;color.SampleDesc.Count=1;color.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            Check(Device->CreateTexture2D(&color,nullptr,&Color));Check(Device->CreateRenderTargetView(Color.Get(),nullptr,&ColorTarget));Check(Device->CreateShaderResourceView(Color.Get(),nullptr,&ColorView));
            D3D11_TEXTURE2D_DESC out{};out.Width=job.Width/(job.Yuy2?2u:4u);out.Height=job.Height*(job.Yuy2?1u:3u)/(job.Yuy2?1u:2u);
            out.MipLevels=1;out.ArraySize=1;out.Format=DXGI_FORMAT_R8G8B8A8_UNORM;out.SampleDesc.Count=1;out.BindFlags=D3D11_BIND_RENDER_TARGET;
            Check(Device->CreateTexture2D(&out,nullptr,&Output));Check(Device->CreateRenderTargetView(Output.Get(),nullptr,&Target));
            out.BindFlags=0;out.Usage=D3D11_USAGE_STAGING;out.CPUAccessFlags=D3D11_CPU_ACCESS_READ;Check(Device->CreateTexture2D(&out,nullptr,&Staging));
            Width=job.Width;Height=job.Height;Yuy2=job.Yuy2;
            }
        }
        ID3D11ShaderResourceView* empty[3]={};Context->PSSetShaderResources(0,3,empty);
        struct {ULONG width,height,yuy2,zoom;float gains[4],crop[4];ULONG source[4];} params={Width,Height,Yuy2,job.Frame.Zoom,{},{},{job.Frame.Width,job.Frame.Height,job.Frame.Bayer,0}};
        float cw=float(job.Frame.Width),ch=float(job.Frame.Height),aspect=float(Width)/Height;
        if(cw/ch>aspect)cw=ch*aspect;else ch=cw/aspect;
        float scale=65536.0f/(job.Frame.Zoom>65536?job.Frame.Zoom:65536);cw*=scale;ch*=scale;
        params.crop[0]=(job.Frame.Width-cw)*0.5f;params.crop[1]=(job.Frame.Height-ch)*0.5f;params.crop[2]=cw/Width;params.crop[3]=ch/Height;
        UINT top=UINT(fmaxf(0,floorf(params.crop[1]+0.5f*params.crop[3])-1));
        UINT bottom=UINT(fminf(float(job.Frame.Height),floorf(params.crop[1]+(Height-0.5f)*params.crop[3])+2));
        bool reuse=UploadedFrame.Width==job.Frame.Width&&UploadedFrame.Height==job.Frame.Height&&UploadedFrame.Bayer==job.Frame.Bayer&&UploadedFrame.Time.Sequence==job.Frame.Time.Sequence&&UploadedFrame.Time.Sof==job.Frame.Time.Sof&&UploadedFrame.Time.Eof==job.Frame.Time.Eof&&
            UploadedFrame.Raw[0]==job.Frame.Raw[0]&&UploadedFrame.Raw[1]==job.Frame.Raw[1]&&top>=UploadedTop&&bottom<=UploadedBottom;
        for(unsigned i=0;!reuse&&i<2;i++) {
            const auto* source=(const unsigned char*)(ULONG_PTR)job.Frame.Raw[i]+size_t(top)*QCAM_STRIDE;
            {
                D3D11_MAPPED_SUBRESOURCE input{};Check(Context->Map(RawBuffer[i].Get(),0,D3D11_MAP_WRITE_DISCARD,0,&input));
                memcpy((unsigned char*)input.pData+size_t(top)*QCAM_STRIDE,source,size_t(bottom-top)*QCAM_STRIDE);
                Context->Unmap(RawBuffer[i].Get(),0);
            }
        }
        if(!reuse){UploadedFrame=job.Frame;UploadedTop=top;UploadedBottom=bottom;}
        for(unsigned i=0;i<3;i++)params.gains[i]=job.Frame.Gains[i]/256.0f;
        Context->UpdateSubresource(Constants.Get(),0,nullptr,&params,0,0);
        ID3D11Buffer* constants=Constants.Get();Context->PSSetConstantBuffers(0,1,&constants);
        D3D11_VIEWPORT viewport={0,0,float(Width),float(Height),0,1};Context->RSSetViewports(1,&viewport);
        Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);Context->VSSetShader(Vs.Get(),nullptr,0);
        bool alternate=Width*Height>1280u*720u;
        ID3D11ShaderResourceView* views[]={alternate?AlternateView[0].Get():View[0].Get(),alternate?AlternateView[1].Get():View[1].Get()};Context->PSSetShaderResources(0,2,views);
        ID3D11RenderTargetView* target=ColorTarget.Get();Context->OMSetRenderTargets(1,&target,nullptr);Context->PSSetShader(alternate?AlternateDemosaic.Get():Demosaic.Get(),nullptr,0);
        Context->Draw(3,0);
        target=Target.Get();Context->OMSetRenderTargets(1,&target,nullptr);
        viewport.Width=float(Width/(Yuy2?2:4));viewport.Height=float(Height*(Yuy2?1:3)/(Yuy2?1:2));Context->RSSetViewports(1,&viewport);
        ID3D11ShaderResourceView* colors=ColorView.Get();Context->PSSetShaderResources(2,1,&colors);Context->PSSetShader(Ps.Get(),nullptr,0);
        Context->Draw(3,0);Context->CopyResource(Staging.Get(),Output.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        Check(Context->Map(Staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        ULONG pitch=Width*(Yuy2?2:1),rows=Height*(Yuy2?1:3)/(Yuy2?1:2);
        if(mapped.RowPitch==pitch)memcpy(bytes,mapped.pData,job.Bytes);
        else for(ULONG y=0;y<rows;y++)memcpy(bytes+size_t(y)*pitch,(const unsigned char*)mapped.pData+size_t(y)*mapped.RowPitch,pitch);
        Context->Unmap(Staging.Get(),0);Check(Device->GetDeviceRemovedReason());
    }
};
static void Run() {
    std::unique_ptr<Renderer> renderer;
    PROCESSOR_NUMBER originalIdeal{};BOOL haveIdeal=GetThreadIdealProcessorEx(GetCurrentThread(),&originalIdeal);bool fastPriority=false;
    PROCESS_POWER_THROTTLING_STATE originalPower{};originalPower.Version=PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    BOOL havePower=GetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&originalPower,sizeof(originalPower));
    HANDLE bridge=INVALID_HANDLE_VALUE;
    while(WaitForSingleObject(StopEvent,1000)==WAIT_TIMEOUT) {
        bridge=CreateFileW(L"\\\\.\\qcom-cam-gpu",GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        if(bridge!=INVALID_HANDLE_VALUE)break;
    }
    if(bridge==INVALID_HANDLE_VALUE)return;
    DWORD returned=0;
    if(!DeviceIoControl(bridge,QCAM_GPU_READY,nullptr,0,nullptr,0,&returned,nullptr)){CloseHandle(bridge);throw std::runtime_error("bridge ready");}

    FrameBytes bytes;
    while(WaitForSingleObject(StopEvent,0)==WAIT_TIMEOUT) {
        QCAM_GPU_JOB job{};
        if(!DeviceIoControl(bridge,QCAM_GPU_WAIT,nullptr,0,&job,sizeof(job),&returned,nullptr)) {
            DWORD error=GetLastError();if(error==ERROR_NO_MORE_ITEMS||error==ERROR_NO_MORE_FILES){if(renderer){renderer.reset();bytes.Reset();SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_NORMAL);SetPriorityClass(GetCurrentProcess(),NORMAL_PRIORITY_CLASS);if(haveIdeal)SetThreadIdealProcessorEx(GetCurrentThread(),&originalIdeal,nullptr);if(havePower)SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&originalPower,sizeof(originalPower));fastPriority=false;}continue;}
            break;
        }
        QCAM_GPU_RESULT result={sizeof(result),QCAM_ABI,job.Id,0,job.Bytes,{}};
        if(job.Bytes>size_t(QCAM_VIDEO_MAX_WIDTH)*QCAM_VIDEO_MAX_HEIGHT*2||!bytes.Ensure(job.Bytes)){break;}
        bool failed=false;
        try {
            if(!fastPriority) {
                SetPriorityClass(GetCurrentProcess(),ABOVE_NORMAL_PRIORITY_CLASS);SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
                SYSTEM_INFO system{};GetSystemInfo(&system);
                if(system.dwNumberOfProcessors>=8){PROCESSOR_NUMBER processor{};processor.Number=7;SetThreadIdealProcessorEx(GetCurrentThread(),&processor,nullptr);}
                else if(haveIdeal)SetThreadIdealProcessorEx(GetCurrentThread(),&originalIdeal,nullptr);
                PROCESS_POWER_THROTTLING_STATE power{};power.Version=PROCESS_POWER_THROTTLING_CURRENT_VERSION;power.ControlMask=PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
                SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof(power));

                fastPriority=true;
            }
            if(!renderer) {
                renderer=std::make_unique<Renderer>();
            }
            renderer->Render(job,bytes.data(),bytes.capacity());
        }catch(const std::exception&){result.Status=0xc0000185;failed=true;}
        if(!DeviceIoControl(bridge,QCAM_GPU_COMPLETE,&result,sizeof(result),bytes.data(),job.Bytes,&returned,nullptr)){break;}
        if(failed)break;
    }
    CloseHandle(bridge);
}
static void WINAPI Control(DWORD control) {
    if(control==SERVICE_CONTROL_STOP||control==SERVICE_CONTROL_SHUTDOWN){ServiceStatus.dwCurrentState=SERVICE_STOP_PENDING;SetServiceStatus(StatusHandle,&ServiceStatus);SetEvent(StopEvent);}
}
static void WINAPI Main(DWORD,wchar_t**) {
    StatusHandle=RegisterServiceCtrlHandlerW(L"qcom_cam_gpu",Control);if(!StatusHandle)return;
    StopEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    ServiceStatus.dwCurrentState=SERVICE_RUNNING;SetServiceStatus(StatusHandle,&ServiceStatus);
    try{Run();}catch(const std::exception&){ServiceStatus.dwWin32ExitCode=ERROR_SERVICE_SPECIFIC_ERROR;ServiceStatus.dwServiceSpecificExitCode=1;}
    ServiceStatus.dwCurrentState=SERVICE_STOPPED;ServiceStatus.dwControlsAccepted=0;SetServiceStatus(StatusHandle,&ServiceStatus);CloseHandle(StopEvent);
}
int wmain(int argc,wchar_t** argv) {
    if(argc==1||argc==2&&!wcscmp(argv[1],L"--service")){SERVICE_TABLE_ENTRYW table[]={{const_cast<wchar_t*>(L"qcom_cam_gpu"),Main},{nullptr,nullptr}};return StartServiceCtrlDispatcherW(table)?0:1;}
    return 2;
}
