#include <windows.h>
#include <d3dkmthk.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <cstdio>
#include "../wddm/abi.h"
using Microsoft::WRL::ComPtr;

static A830_DISPLAY_TOPOLOGY sample(){
    D3DKMT_ADAPTERINFO adapters[32]{};
    D3DKMT_ENUMADAPTERS2 list{32,adapters};
    A830_DISPLAY_TOPOLOGY t{};
    if(D3DKMTEnumAdapters2(&list)<0)return t;
    for(UINT i=0;i<list.NumAdapters;i++){
        auto h=adapters[i].hAdapter;
        A830_DISPLAY_TOPOLOGY data{};
        D3DKMT_QUERYADAPTERINFO q{h,KMTQAITYPE_UMDRIVERPRIVATE,&data,sizeof(data)};
        auto status=D3DKMTQueryAdapterInfo(&q);
        if(status>=0 && data.Adapter.Chip==0x44050001){
            if(!data.HardwareVersion && !data.DpuStatus){
                q.PrivateDriverDataSize=offsetof(A830_DISPLAY_TOPOLOGY,ScalerVersion);
                D3DKMTQueryAdapterInfo(&q);
                if(!data.HardwareVersion && !data.DpuStatus){
                    q.PrivateDriverDataSize=offsetof(A830_DISPLAY_TOPOLOGY,AlphaQueries);
                    D3DKMTQueryAdapterInfo(&q);
                }
            }
            t=data;
        }
        D3DKMT_CLOSEADAPTER close{h};
        D3DKMTCloseAdapter(&close);
    }
    printf("hw=%x status=%x/%x capacity=%u queries=%u planes=%u set=%u/%x commits=%u primary=%u overlay=%u alpha(query/accepted/commit/mismatch)=%u/%u/%u/%u mask=%x op=%x,%x fmt=%x,%x const=%x,%x\n",
        t.HardwareVersion,t.Adapter.Status,t.DpuStatus,t.OverlayCapacity,t.SupportQueries[2],t.LastPlaneCount,t.SetPlaneCalls,t.LastSetStatus,
        t.OverlayCommits,t.PrimaryPresentId,t.OverlayPresentId,t.AlphaQueries,t.AlphaAccepted,t.AlphaCommits,t.AlphaMismatch,t.LastAlphaMask,
        t.LastAlphaOp[0],t.LastAlphaOp[1],t.LastAlphaFormat[0],t.LastAlphaFormat[1],t.LastAlphaConstant[0],t.LastAlphaConstant[1]);
    printf("active=%x pipe=%x mixer=%x tx=%u line=%u frame=%u flush=%x fetch=%x pipes=%x stage=%x,%x\n",
        t.OverlayActiveMask,t.LatchedPipeMask,t.LatchedMixerMask,t.TransactionState,t.TransactionLine,t.TransactionFrame,
        t.TransactionFlush,t.TransactionFetchActive,t.TransactionPipeActive,t.TransactionStage0,t.TransactionStage1);
    printf("scaler=%x available=%u scale(query/accepted/commit/mismatch)=%u/%u/%u/%u mode=%x phase=%x,%x size=%x->%x\n",
        t.ScalerVersion,t.ScaleAvailable,t.ScaleQueries,t.ScaleAccepted,t.ScaleCommits,t.ScaleMismatch,
        t.ScaleMode,t.ScaleStepX,t.ScaleStepY,t.ScaleSourceSize,t.ScaleDestinationSize);
    for(unsigned i=0;i<t.LastPlaneCount && i<2;i++)
        printf("layer=%u format=%u direct=%u blend=%u flags=%x rotation=%u color=%u quality=%u clip=%d,%d,%d,%d src=%d,%d,%d,%d dst=%d,%d,%d,%d\n",
            t.Layer[i],t.Format[i],t.Direct[i],t.Blend[i],t.PlaneFlags[i],t.Rotation[i],t.ColorSpace[i],t.StretchQuality[i],
            t.ClipRect[i][0],t.ClipRect[i][1],t.ClipRect[i][2],t.ClipRect[i][3],
            t.SourceRect[i][0],t.SourceRect[i][1],t.SourceRect[i][2],t.SourceRect[i][3],
            t.DestinationRect[i][0],t.DestinationRect[i][1],t.DestinationRect[i][2],t.DestinationRect[i][3]);
    fflush(stdout);
    return t;
}

struct TestOrientation {
    DEVMODEW original{};
    bool changed=false;

    bool portrait(){
        original.dmSize=sizeof(original);
        if(!EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&original))return false;
        if(original.dmPelsHeight>=original.dmPelsWidth)return true;
        DEVMODEW mode=original;
        mode.dmFields=DM_DISPLAYORIENTATION|DM_PELSWIDTH|DM_PELSHEIGHT;
        mode.dmDisplayOrientation=(original.dmDisplayOrientation+1)%4;
        mode.dmPelsWidth=original.dmPelsHeight;
        mode.dmPelsHeight=original.dmPelsWidth;
        changed=ChangeDisplaySettingsExW(nullptr,&mode,nullptr,0,nullptr)==DISP_CHANGE_SUCCESSFUL;
        if(changed)Sleep(2000);
        return changed;
    }

    ~TestOrientation(){
        if(changed)ChangeDisplaySettingsExW(nullptr,&original,nullptr,0,nullptr);
    }
};

#define CHECK(call) do { HRESULT hr=(call); if(FAILED(hr)){printf("%s failed %08lx\n",#call,hr);return 2;} } while(0)
int main(int argc,char **argv){
    if(argc==1)return sample().HardwareVersion?0:1;
    FILE *log=nullptr;
    if(argc>2 && freopen_s(&log,argv[2],"w",stdout))return 2;
    setvbuf(stdout,nullptr,_IONBF,0);
    TestOrientation orientation;
    if(argc>3 && !strcmp(argv[3],"portrait") && !orientation.portrait()){
        puts("Could not set portrait mode");
        return 8;
    }
    const auto before=sample();
    if(!before.HardwareVersion)return 1;
    SetProcessDPIAware();
    const int w=GetSystemMetrics(SM_CXSCREEN),h=GetSystemMetrics(SM_CYSCREEN);
    const bool enlarge=!strcmp(argv[1],"upscale");
    const bool shrink=!strcmp(argv[1],"downscale");
    const bool scaled=enlarge || shrink;
    const bool underlay=scaled || !strcmp(argv[1],"underlay");
    if(scaled && !before.ScaleAvailable)return 7;
    const bool full=underlay || !strcmp(argv[1],"full");
    const int width=full?w:w/2,height=full?h:h/2;
    const int bufferWidth=enlarge?width/2:shrink?width*5/4:width;
    const int bufferHeight=enlarge?height/2:shrink?height*5/4:height;
    printf("desktop %dx%d window %dx%d buffer %dx%d\n",w,h,width,height,bufferWidth,bufferHeight);
    HWND window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,
        L"STATIC",L"MPO alpha test",WS_POPUP,(w-width)/2,(h-height)/2,width,height,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
    if(!window)return 2;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    CHECK(device.As(&dxgi));
    CHECK(dxgi->GetAdapter(&adapter));
    CHECK(adapter->GetParent(IID_PPV_ARGS(&factory)));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width=bufferWidth;desc.Height=bufferHeight;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount=3;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode=underlay?DXGI_ALPHA_MODE_IGNORE:DXGI_ALPHA_MODE_PREMULTIPLIED;
    ComPtr<IDXGISwapChain1> chain;
    CHECK(factory->CreateSwapChainForComposition(device.Get(),&desc,nullptr,&chain));
    ComPtr<IDCompositionDevice> compositor;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    CHECK(DCompositionCreateDevice(dxgi.Get(),IID_PPV_ARGS(&compositor)));
    CHECK(compositor->CreateTargetForHwnd(window,TRUE,&target));
    CHECK(compositor->CreateVisual(&visual));
    CHECK(visual->SetContent(chain.Get()));
    if(scaled){
        D2D_MATRIX_3X2_F transform{};
        transform._11=float(width)/bufferWidth;
        transform._22=float(height)/bufferHeight;
        CHECK(visual->SetTransform(transform));
        CHECK(visual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR));
    }
    CHECK(target->SetRoot(visual.Get()));
    CHECK(compositor->Commit());
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> view;
    CHECK(chain->GetBuffer(0,IID_PPV_ARGS(&buffer)));
    CHECK(device->CreateRenderTargetView(buffer.Get(),nullptr,&view));
    ShowWindow(window,SW_SHOWNOACTIVATE);
    HWND badge=nullptr;
    if(underlay){
        badge=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TOOLWINDOW,L"STATIC",L"MPO",WS_POPUP|SS_CENTER,100,120,300,100,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
        if(!badge || !SetLayeredWindowAttributes(badge,0,128,LWA_ALPHA))return 2;
        ShowWindow(badge,SW_SHOWNOACTIVATE);
    }
    auto start=GetTickCount64();
    unsigned frames=0;
    while(GetTickCount64()-start<5000 && IsWindow(window)){
        MSG msg;
        while(PeekMessage(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessage(&msg);}
        float phase=float(GetTickCount64()-start)/5000.f;
        if(badge && frames%5==0)SetWindowPos(badge,HWND_TOPMOST,int(phase*(w-300)),120,300,100,SWP_NOACTIVATE);
        float color[]={0.08f,0.15f+phase*0.18f,0.4f,underlay?1.0f:0.5f};
        context->ClearRenderTargetView(view.Get(),color);
        CHECK(chain->Present(1,0));
        if(++frames%30==0)sample();
    }
    auto after=sample();
    if(badge)DestroyWindow(badge);
    DestroyWindow(window);
    printf("frames=%u alpha commits=%u mismatches=%u\n",frames,after.AlphaCommits-before.AlphaCommits,
           after.AlphaMismatch-before.AlphaMismatch);
    Sleep(1000);
    auto exitState=sample();
    if(!exitState.HardwareVersion || exitState.Adapter.Status || exitState.DpuStatus)return 5;
    if(after.AlphaMismatch!=before.AlphaMismatch || after.Adapter.Status)return 4;
    if(scaled){
        unsigned commits=after.ScaleCommits-before.ScaleCommits;
        unsigned mismatches=after.ScaleMismatch-before.ScaleMismatch;
        printf("scale commits=%u mismatches=%u\n",commits,mismatches);
        if(mismatches)return 4;
        if(!commits)return 3;
    }else if(after.AlphaCommits==before.AlphaCommits)return 3;
    if(exitState.OverlayActiveMask && exitState.PrimaryPresentId==after.PrimaryPresentId &&
       exitState.OverlayPresentId==after.OverlayPresentId && exitState.TransactionFrame==after.TransactionFrame)return 6;
    return 0;
}
