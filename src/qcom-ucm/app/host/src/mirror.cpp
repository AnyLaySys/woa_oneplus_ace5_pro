#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d3d11_4.h>
#include <algorithm>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <wrl/client.h>
#include "mirror.h"
#include "../../MirrorShare.h"


#define TRY(x) do{HRESULT hr_=(x);if(FAILED(hr_))return hr_;}while(0)

struct Mirror:Exchange {
    Mirror():Exchange(true){}
    bool win=false;
    View view{};
    HWND window=nullptr;
    HHOOK keyboard=nullptr;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    UINT32 contacts[10]{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<IMFTransform> decoder;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> blit;
    ComPtr<ID3D11VideoProcessorEnumerator> formats;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<ID3D11VideoProcessorOutputView> target;
    ComPtr<IMFSample> current;
    bool closed=false;

    ~Mirror(){
        if(keyboard)UnhookWindowsHookEx(keyboard);
        if(window){
            SetWindowLongPtrW(window,GWLP_USERDATA,0);
            DestroyWindow(window);
        }
        current.Reset();
        decoder.Reset();
        MFShutdown();
        CoUninitialize();
    }

    RECT viewport(int w,int h){
        int a=std::min(w,h*view.width/view.height),b=std::min(h,w*view.height/view.width);
        return {(w-a)/2,(h-b)/2,(w-a)/2+a,(h-b)/2+b};
    }

    static LRESULT CALLBACK winKey(int code,WPARAM msg,LPARAM data){
        if(code==HC_ACTION){
            DWORD key=reinterpret_cast<KBDLLHOOKSTRUCT*>(data)->vkCode;
            if(key==VK_LWIN||key==VK_RWIN){
                HWND hwnd=GetFocus();
                if(hwnd&&hwnd==GetForegroundWindow()&&PostMessageW(hwnd,UINT(msg),key,0))return 1;
            }
        }
        return CallNextHookEx(nullptr,code,msg,data);
    }

    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto m=reinterpret_cast<Mirror*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(!m)return DefWindowProcW(hwnd,msg,w,l);
        RECT r;
        GetClientRect(hwnd,&r);
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        BYTE id=0,kind=2;
        WORD flags=0;
        switch(msg){
        case WM_SETFOCUS:
            m->keyboard=SetWindowsHookExW(WH_KEYBOARD_LL,winKey,GetModuleHandleW(nullptr),0);
            return 0;
        case WM_DROPFILES:{
            auto drop=reinterpret_cast<HDROP>(w);
            if(DragQueryPoint(drop,&p)){
                RECT area=m->viewport(r.right,r.bottom);
                if(PtInRect(&area,p)){
                    p.x=MulDiv(p.x-area.left,65535,area.right-area.left);
                    p.y=MulDiv(p.y-area.top,65535,area.bottom-area.top);
                    m->enqueue(drop,Drop,p);
                }
            }
            DragFinish(drop);
            return 0;
        }
        case WM_CHAR:
            if(w>=32&&w!=127)command(&m->view,7,0,0,0,WORD(w));
            return 0;
        case WM_KILLFOCUS:
            m->win=false;
            UnhookWindowsHookEx(m->keyboard);
            m->keyboard=nullptr;
            command(&m->view,6,0,0,0,0);
            ZeroMemory(m->contacts,sizeof(m->contacts));
            return 0;
        case WM_CLOSE:m->closed=true;return 0;
        case WM_SIZE:
            if(w!=SIZE_MINIMIZED&&m->swap){
                m->target.Reset();
                m->swap->ResizeBuffers(0,0,0,DXGI_FORMAT_UNKNOWN,0);
                if(m->current)m->present();
            }
            return 0;
        case WM_KEYDOWN:case WM_KEYUP:case WM_SYSKEYDOWN:case WM_SYSKEYUP:
            if(w==VK_LWIN||w==VK_RWIN)m->win=msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN;
            if(w==VK_PROCESSKEY||w==VK_PACKET)return 0;
            if(w==VK_F4&&(l&(1<<29)))return DefWindowProcW(hwnd,msg,w,l);
            if(w==VK_F11){
                if(!(l&(1<<30))){
                    if(GetWindowLongW(hwnd,GWL_STYLE)&WS_CAPTION){
                        GetWindowPlacement(hwnd,&m->placement);
                        MONITORINFO info{sizeof(info)};
                        GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&info);
                        auto a=info.rcMonitor;
                        SetWindowLongW(hwnd,GWL_STYLE,WS_POPUP|WS_VISIBLE);
                        SetWindowPos(hwnd,HWND_TOP,a.left,a.top,a.right-a.left,a.bottom-a.top,SWP_FRAMECHANGED);
                    }else{
                        SetWindowLongW(hwnd,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE);
                        SetWindowPlacement(hwnd,&m->placement);
                    }
                }
            }else command(&m->view,3,msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN,0,0,WORD(w));
            return 0;
        case WM_POINTERDOWN:case WM_POINTERUPDATE:case WM_POINTERUP:{
            UINT32 pointer=GET_POINTERID_WPARAM(w);
            POINTER_INPUT_TYPE type;
            if(!GetPointerType(pointer,&type)||type!=PT_TOUCH)return DefWindowProcW(hwnd,msg,w,l);
            kind=4;
            flags=msg==WM_POINTERDOWN?1:msg==WM_POINTERUPDATE?2:0;
            while(id<10&&m->contacts[id]!=(flags==1?0:pointer))id++;
            if(id==10)return 0;
            m->contacts[id]=flags?pointer:0;
            ScreenToClient(hwnd,&p);
            break;
        }
        case WM_MOUSEWHEEL:
            flags=MOUSEEVENTF_WHEEL;
            id=GET_WHEEL_DELTA_WPARAM(w)>0?1:255;
            ScreenToClient(hwnd,&p);
            break;
        case WM_LBUTTONDOWN:case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:case WM_MBUTTONUP:
            if(msg==WM_LBUTTONUP&&GetCapture()==hwnd&&!PtInRect(&r,p)){
                ReleaseCapture();
                ClientToScreen(hwnd,&p);
                m->setDropTarget(p);
                command(&m->view,8,0,0,0,0);
                return 0;
            }
            flags=WORD(2<<((msg-WM_LBUTTONDOWN)/3*2+(msg-WM_LBUTTONDOWN)%3));
            if(flags&0x2a)SetCapture(hwnd);
            else ReleaseCapture();
            break;
        case WM_MOUSEMOVE:break;
        default:return DefWindowProcW(hwnd,msg,w,l);
        }
        point(&m->view,r.right,r.bottom,p.x,p.y,kind,id,flags);
        return 0;
    }

    HRESULT start(bool zh){
        TRY(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
        TRY(MFStartup(MF_VERSION));
        WNDCLASSW wc{};
        wc.lpfnWndProc=proc;
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
        wc.lpszClassName=L"UsbMirror";
        RegisterClassW(&wc);
        RECT work{},rect{};
        if(!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0))return HRESULT_FROM_WIN32(GetLastError());
        AdjustWindowRect(&rect,WS_OVERLAPPEDWINDOW,FALSE);
        int border=rect.right-rect.left,caption=rect.bottom-rect.top;
        auto area=viewport(std::min(view.width,int(work.right-work.left)-border),std::min(view.height,int(work.bottom-work.top)-caption));
        int width=area.right-area.left+border,height=area.bottom-area.top+caption;
        window=CreateWindowW(wc.lpszClassName,zh?L"\u5c4f\u5e55\u955c\u50cf":L"Screen mirroring",WS_OVERLAPPEDWINDOW,
            (work.left+work.right-width)/2,(work.top+work.bottom-height)/2,width,height,nullptr,nullptr,wc.hInstance,nullptr);
        if(!window)return HRESULT_FROM_WIN32(GetLastError());
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        DragAcceptFiles(window,TRUE);
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=2;
        desc.OutputWindow=window;
        desc.Windowed=TRUE;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        TRY(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&desc,&swap,&device,nullptr,&context));
        ComPtr<ID3D11Multithread> threads;
        TRY(device.As(&threads));
        threads->SetMultithreadProtected(TRUE);
        TRY(device.As(&video));
        TRY(context.As(&blit));
        UINT token;
        TRY(MFCreateDXGIDeviceManager(&token,&manager));
        TRY(manager->ResetDevice(device.Get(),token));
        MFT_REGISTER_TYPE_INFO input{MFMediaType_Video,MFVideoFormat_HEVC};
        IMFActivate **list;
        UINT32 count;
        TRY(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER,MFT_ENUM_FLAG_SYNCMFT|MFT_ENUM_FLAG_SORTANDFILTER,&input,nullptr,&list,&count));
        for(UINT32 i=0;i<count;i++){
            if(!decoder)list[i]->ActivateObject(IID_PPV_ARGS(&decoder));
            list[i]->Release();
        }
        CoTaskMemFree(list);
        if(!decoder)return MF_E_TOPO_CODEC_NOT_FOUND;
        TRY(decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,reinterpret_cast<ULONG_PTR>(manager.Get())));
        ComPtr<IMFAttributes> attrs;
        TRY(decoder->GetAttributes(&attrs));
        attrs->SetUINT32(MF_LOW_LATENCY,1);
        ShowWindow(window,SW_SHOW);
        return S_OK;
    }

    HRESULT output(){
        for(DWORD i=0;;i++){
            ComPtr<IMFMediaType> media;
            TRY(decoder->GetOutputAvailableType(0,i,&media));
            GUID subtype;
            TRY(media->GetGUID(MF_MT_SUBTYPE,&subtype));
            if(subtype==MFVideoFormat_NV12)return decoder->SetOutputType(0,media.Get(),0);
        }
    }

    HRESULT configure(){
        current.Reset();
        target.Reset();
        decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0);
        ComPtr<IMFMediaType> media;
        TRY(MFCreateMediaType(&media));
        media->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
        media->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_HEVC);
        MFSetAttributeSize(media.Get(),MF_MT_FRAME_SIZE,view.width,view.height);
        TRY(decoder->SetInputType(0,media.Get(),0));
        TRY(output());
        TRY(decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0));
        return decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0);
    }

    HRESULT present(){
        ComPtr<IMFMediaBuffer> buffer;
        TRY(current->GetBufferByIndex(0,&buffer));
        ComPtr<IMFDXGIBuffer> dx;
        TRY(buffer.As(&dx));
        ComPtr<ID3D11Texture2D> texture,back;
        TRY(dx->GetResource(IID_PPV_ARGS(&texture)));
        TRY(swap->GetBuffer(0,IID_PPV_ARGS(&back)));
        D3D11_TEXTURE2D_DESC desc;
        back->GetDesc(&desc);
        if(!target){
            D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
            content.InputWidth=view.width;
            content.InputHeight=view.height;
            content.OutputWidth=desc.Width;
            content.OutputHeight=desc.Height;
            content.InputFrameRate=content.OutputFrameRate={120,1};
            TRY(video->CreateVideoProcessorEnumerator(&content,&formats));
            TRY(video->CreateVideoProcessor(formats.Get(),0,&processor));
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC dest{};
            dest.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;
            TRY(video->CreateVideoProcessorOutputView(back.Get(),formats.Get(),&dest,&target));
            RECT src{0,0,view.width,view.height},dst=viewport(desc.Width,desc.Height);
            blit->VideoProcessorSetStreamSourceRect(processor.Get(),0,TRUE,&src);
            blit->VideoProcessorSetStreamDestRect(processor.Get(),0,TRUE,&dst);
        }
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC src{};
        src.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;
        TRY(dx->GetSubresourceIndex(&src.Texture2D.ArraySlice));
        ComPtr<ID3D11VideoProcessorInputView> input;
        TRY(video->CreateVideoProcessorInputView(texture.Get(),formats.Get(),&src,&input));
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.Get();
        TRY(blit->VideoProcessorBlt(processor.Get(),target.Get(),0,1,&stream));
        return swap->Present(0,0);
    }

    HRESULT decode(const BYTE *data,DWORD size){
        ComPtr<IMFMediaBuffer> buffer;
        TRY(MFCreateMemoryBuffer(size,&buffer));
        BYTE *bytes;
        TRY(buffer->Lock(&bytes,nullptr,nullptr));
        memcpy(bytes,data,size);
        buffer->Unlock();
        buffer->SetCurrentLength(size);
        ComPtr<IMFSample> sample;
        TRY(MFCreateSample(&sample));
        TRY(sample->AddBuffer(buffer.Get()));
        sample->SetSampleTime(MFGetSystemTime());
        TRY(decoder->ProcessInput(0,sample.Get(),0));
        for(;;){
            MFT_OUTPUT_DATA_BUFFER out{};
            DWORD status;
            HRESULT hr=decoder->ProcessOutput(0,1,&out,&status);
            if(out.pEvents)out.pEvents->Release();
            if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return S_OK;
            if(hr==MF_E_TRANSFORM_STREAM_CHANGE){TRY(output());continue;}
            TRY(hr);
            current.Attach(out.pSample);
            TRY(present());
        }
    }
};

extern "C" __declspec(dllexport) HRESULT MirrorUpdate(Mirror **state,const BYTE *frame,size_t size,void *events,Send send,bool zh){
    if(size){
        int w=frame[0]|frame[1]<<8,h=frame[2]|frame[3]<<8;
        if(!w||!h||w>8192||h>8192)return E_INVALIDARG;
        if(!*state){
            auto m=*state=new(std::nothrow) Mirror;
            if(!m)return E_OUTOFMEMORY;
            m->view={w,h,events,send};
            TRY(m->start(zh));
            TRY(m->configure());
        }else if((*state)->view.width!=w||(*state)->view.height!=h){
            (*state)->view={w,h,events,send};
            TRY((*state)->configure());
        }
        TRY((*state)->decode(frame+4,DWORD(size-4)));
    }
    MSG msg;
    while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
        if(msg.hwnd==(*state)->window&&msg.message==WM_KEYDOWN&&!(*state)->win&&GetKeyState(VK_CONTROL)>=0&&GetKeyState(VK_MENU)>=0){
            WPARAM k=msg.wParam;
            if(k==VK_PROCESSKEY||k==VK_PACKET||k==VK_SPACE||(k>='0'&&k<='Z')||
               (k>=VK_NUMPAD0&&k<=VK_DIVIDE)||(k>=VK_OEM_1&&k<=VK_OEM_102)){
                TranslateMessage(&msg);
                continue;
            }
        }
        DispatchMessageW(&msg);
    }
    return (*state)->closed?S_FALSE:S_OK;
}

extern "C" __declspec(dllexport) void MirrorClose(Mirror *state){delete state;}
