#define NOMINMAX
#include <windows.h>
#include <future>
#include <d3d11_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <codecapi.h>
#include "../MirrorShare.h"
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;

struct Mirror:Exchange {
    Mirror():Exchange(false){timeBeginPeriod(1);}
    POINT origin{};
    GraphicsCaptureSession session{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    com_ptr<ID3D11VideoDevice> video;
    com_ptr<ID3D11VideoContext> context;
    com_ptr<ID3D11VideoProcessorEnumerator> formats;
    com_ptr<ID3D11VideoProcessor> processor;
    com_ptr<ID3D11VideoProcessorOutputView> targets[2];
    com_ptr<IMFDXGIDeviceManager> manager;
    com_ptr<IMFTransform> encoder;
    com_ptr<IMFMediaEventGenerator> events;
    com_ptr<IMFSample> samples[2];
    unsigned slot=0;
    DWORD fps,rate;
    winrt::Windows::Graphics::SizeInt32 size;
    HSYNTHETICPOINTERDEVICE touch=nullptr;
    POINTER_TYPE_INFO contacts[10]{};
    bool keys[256]{};
    DWORD buttons=0;
    LONGLONG time=0,interval,due;
    bool ready=false;

    ~Mirror(){
        timeEndPeriod(1);
        release();
        if(session)session.Close();
        if(pool)pool.Close();
        if(encoder)encoder.as<IMFShutdown>()->Shutdown();
        MFShutdown();
    }

    void release(){
        if(touch){
            DestroySyntheticPointerDevice(touch);
            touch=nullptr;
            ZeroMemory(contacts,sizeof(contacts));
        }
        for(int i=1;i<256;i++)if(keys[i])control(3,0,0,0,WORD(i));
        if(buttons)mouse_event(buttons<<1,0,0,0,0);
        buttons=0;
    }

    void start(DWORD requested){
        rate=requested;
        check_hresult(MFStartup(MF_VERSION));
        DEVMODEW mode{};
        mode.dmSize=sizeof(mode);
        check_bool(EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&mode));
        fps=std::min(mode.dmDisplayFrequency,rate);
        interval=10000000/fps;
        due=mode.dmDisplayFrequency%fps?0:-1;
        UINT width=mode.dmPelsWidth,height=mode.dmPelsHeight;
        size={int(width),int(height)};
        com_ptr<ID3D11Device> device;
        check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,device.put(),nullptr,nullptr));
        device.as<ID3D11Multithread>()->SetMultithreadProtected(TRUE);
        com_ptr<ID3D11DeviceContext> immediate;
        device->GetImmediateContext(immediate.put());
        context=immediate.as<ID3D11VideoContext>();
        video=device.as<ID3D11VideoDevice>();
        auto capture=std::async(std::launch::async,[&]{
            auto interop=get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
            GraphicsCaptureItem item{nullptr};
            check_hresult(interop->CreateForMonitor(MonitorFromPoint({},MONITOR_DEFAULTTOPRIMARY),guid_of<GraphicsCaptureItem>(),put_abi(item)));
            Direct3D11::IDirect3DDevice dx{nullptr};
            check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device.as<IDXGIDevice>().get(),reinterpret_cast<IInspectable**>(put_abi(dx))));
            pool=Direct3D11CaptureFramePool::CreateFreeThreaded(dx,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,size);
            session=pool.CreateCaptureSession(item);
            session.IsCursorCaptureEnabled(false);
            session.MinUpdateInterval(std::chrono::milliseconds(due<0&&fps<mode.dmDisplayFrequency?1000/fps:0));
            session.StartCapture();
        });
        constexpr CLSID iris{0xa9d65645,0x996b,0x4af7,{0x8e,0x31,0x6e,0x1d,0xcd,0x74,0xa5,0x29}};
        check_hresult(CoCreateInstance(iris,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(encoder.put())));
        com_ptr<IMFAttributes> attributes;
        check_hresult(encoder->GetAttributes(attributes.put()));
        check_hresult(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK,1));
        attributes->SetUINT32(MF_LOW_LATENCY,1);
        UINT token;
        check_hresult(MFCreateDXGIDeviceManager(&token,manager.put()));
        check_hresult(manager->ResetDevice(device.get(),token));
        check_hresult(encoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,reinterpret_cast<ULONG_PTR>(manager.get())));
        for(bool out:{true,false}){
            com_ptr<IMFMediaType> media;
            check_hresult(MFCreateMediaType(media.put()));
            media->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
            media->SetGUID(MF_MT_SUBTYPE,out?MFVideoFormat_HEVC:MFVideoFormat_NV12);
            MFSetAttributeRatio(media.get(),MF_MT_FRAME_RATE,fps,1);
            MFSetAttributeRatio(media.get(),MF_MT_PIXEL_ASPECT_RATIO,1,1);
            media->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
            MFSetAttributeSize(media.get(),MF_MT_FRAME_SIZE,width,height);
            if(out){
                media->SetUINT32(MF_MT_MPEG2_PROFILE,eAVEncH265VProfile_Main_420_8);
                media->SetUINT32(MF_MT_MPEG2_LEVEL,eAVEncH265VLevel6_2);
                media->SetUINT32(MF_MT_AVG_BITRATE,240000000);
                check_hresult(encoder->SetOutputType(0,media.get(),0));
            }else check_hresult(encoder->SetInputType(0,media.get(),0));
        }
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputWidth=desc.OutputWidth=width;
        desc.InputHeight=desc.OutputHeight=height;
        desc.InputFrameRate=desc.OutputFrameRate={fps,1};
        check_hresult(video->CreateVideoProcessorEnumerator(&desc,formats.put()));
        check_hresult(video->CreateVideoProcessor(formats.get(),0,processor.put()));
        D3D11_TEXTURE2D_DESC texture{width,height,1,1,DXGI_FORMAT_NV12,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,D3D11_RESOURCE_MISC_SHARED};
        for(unsigned i=0;i<2;i++){
            com_ptr<ID3D11Texture2D> nv12;
            check_hresult(device->CreateTexture2D(&texture,nullptr,nv12.put()));
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view{};
            view.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;
            check_hresult(video->CreateVideoProcessorOutputView(nv12.get(),formats.get(),&view,targets[i].put()));
            com_ptr<IMFMediaBuffer> buffer;
            check_hresult(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D),nv12.get(),0,FALSE,buffer.put()));
            check_hresult(MFCreateSample(samples[i].put()));
            check_hresult(samples[i]->AddBuffer(buffer.get()));
        }

        events=encoder.as<IMFMediaEventGenerator>();
        check_hresult(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0));
        check_hresult(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0));
        capture.get();
    }

    DWORD next(BYTE *bytes,DWORD limit){
        com_ptr<IMFMediaEvent> event;
        HRESULT hr=events->GetEvent(MF_EVENT_FLAG_NO_WAIT,event.put());
        if(hr!=MF_E_NO_EVENTS_AVAILABLE){
            check_hresult(hr);
            check_hresult(event->GetStatus(&hr));
            check_hresult(hr);
            MediaEventType kind;
            check_hresult(event->GetType(&kind));
            if(kind==METransformHaveOutput){
                MFT_OUTPUT_DATA_BUFFER out{};
                com_ptr<IMFSample> result;
                DWORD status;
                hr=encoder->ProcessOutput(0,1,&out,&status);
                if(out.pEvents)out.pEvents->Release();
                result.attach(out.pSample);
                check_hresult(hr);
                DWORD length;
                check_hresult(result->GetTotalLength(&length));
                if(length>limit)throw_hresult(MF_E_BUFFERTOOSMALL);
                com_ptr<IMFMediaBuffer> data;
                check_hresult(result->GetBufferByIndex(0,data.put()));
                BYTE *p;
                check_hresult(data->Lock(&p,nullptr,nullptr));
                memcpy(bytes,p,length);
                data->Unlock();
                return length;
            }
            if(kind!=METransformNeedInput)return 0;
            ready=true;
        }
        if(!ready)return 0;
        auto frame=pool.TryGetNextFrame();
        if(!frame)return 0;
        if(auto newer=pool.TryGetNextFrame())frame=newer;
        if(frame.ContentSize()!=size)return MAXDWORD;
        if(due>=0){
            auto now=frame.SystemRelativeTime().count();
            if(now<due)return 0;
            due=now+(interval-(now-due)%interval);
        }
        auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        com_ptr<ID3D11Texture2D> source;
        check_hresult(access->GetInterface(IID_PPV_ARGS(source.put())));
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC view{};
        view.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;
        com_ptr<ID3D11VideoProcessorInputView> input;
        check_hresult(video->CreateVideoProcessorInputView(source.get(),formats.get(),&view,input.put()));
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.get();
        check_hresult(context->VideoProcessorBlt(processor.get(),targets[slot].get(),0,1,&stream));
        auto &sample=samples[slot];
        sample->SetSampleTime(time);
        sample->SetSampleDuration(interval);
        check_hresult(encoder->ProcessInput(0,sample.get(),0));
        slot^=1;
        time+=interval;
        ready=false;
        return 0;
    }

    void control(BYTE kind,BYTE id,WORD x,WORD y,WORD flags){
        INPUT input{};
        if(kind==6){release();return;}
        if(kind==7){
            INPUT pair[2]{};
            for(auto &key:pair){
                key.type=INPUT_KEYBOARD;
                key.ki.wScan=flags;
                key.ki.dwFlags=KEYEVENTF_UNICODE;
            }
            pair[1].ki.dwFlags|=KEYEVENTF_KEYUP;
            SendInput(2,pair,sizeof(INPUT));
            return;
        }
        if(kind==8){
            if(!(buttons&MOUSEEVENTF_LEFTDOWN))return;
            control(3,1,0,0,VK_ESCAPE);
            SetCursorPos(origin.x,origin.y);
            mouse_event(MOUSEEVENTF_LEFTUP,0,0,0,0);
            buttons&=~MOUSEEVENTF_LEFTDOWN;
            control(3,0,0,0,VK_ESCAPE);
            if(auto view=explorer(GetAncestor(WindowFromPoint(origin),GA_ROOT))){
                ComPtr<IDataObject> selection;
                FORMATETC format{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
                STGMEDIUM data{};
                if(SUCCEEDED(view->Items(SVGIO_SELECTION,IID_PPV_ARGS(&selection)))&&SUCCEEDED(selection->GetData(&format,&data))){
                    enqueue(static_cast<HDROP>(data.hGlobal),Drop);
                    ReleaseStgMedium(&data);
                }
            }
            return;
        }
        if(kind==2){
            if(flags&MOUSEEVENTF_LEFTDOWN)origin=screen(x,y);
            input.type=INPUT_MOUSE;
            auto &m=input.mi;
            m.dx=x;
            m.dy=y;
            m.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|flags;
            m.mouseData=DWORD(int(static_cast<signed char>(id))*WHEEL_DELTA);
            buttons|=flags&0x2a;
            buttons&=~((flags&0x54)>>1);
        }else if(kind==3&&flags<256){
            input.type=INPUT_KEYBOARD;
            keys[flags]=id!=0;
            input.ki.wVk=flags;
            input.ki.dwFlags=id?0:KEYEVENTF_KEYUP;
            if((flags>=VK_PRIOR&&flags<=VK_DELETE)||(flags>=VK_LWIN&&flags<=VK_APPS))input.ki.dwFlags|=KEYEVENTF_EXTENDEDKEY;
        }else if(kind==4&&id<10){
            if(!touch)touch=CreateSyntheticPointerDevice(PT_TOUCH,10,POINTER_FEEDBACK_DEFAULT);
            auto &c=contacts[id];
            c.type=PT_TOUCH;
            auto &p=c.touchInfo.pointerInfo;
            p.pointerType=PT_TOUCH;
            p.pointerId=id+1;
            p.ptPixelLocation={MulDiv(x,size.Width-1,65535),MulDiv(y,size.Height-1,65535)};
            p.pointerFlags=flags==0?POINTER_FLAG_UP:(flags==1?POINTER_FLAG_DOWN:POINTER_FLAG_UPDATE)|POINTER_FLAG_INRANGE|POINTER_FLAG_INCONTACT;
            POINTER_TYPE_INFO active[10];
            UINT count=0;
            for(auto &point:contacts)if(point.type==PT_TOUCH)active[count++]=point;
            InjectSyntheticPointerInput(touch,active,count);
            if(flags)p.pointerFlags=POINTER_FLAG_UPDATE|POINTER_FLAG_INRANGE|POINTER_FLAG_INCONTACT;
            else c={};
            return;
        }else return;
        SendInput(1,&input,sizeof(input));
    }
};

extern "C" __declspec(dllexport) HRESULT Capture(Mirror **state,BYTE *frame,DWORD limit,DWORD *length,const BYTE *command,DWORD rate){
    if(!frame){
        delete *state;
        *state=nullptr;
        return S_OK;
    }
    try{
        if(!*state){
            *state=new Mirror;
            (*state)->start(rate);
        }
        auto &m=**state;
        if(command){
            auto words=reinterpret_cast<const WORD*>(command);
            m.control(command[0],command[1],words[1],words[2],words[3]);
        }
        if(!limit){*length=0;return S_OK;}
        *length=m.rate==rate?m.next(frame,limit):MAXDWORD;
        if(*length && *length!=MAXDWORD){
            auto header=reinterpret_cast<WORD*>(frame);
            header[-2]=WORD(m.size.Width);
            header[-1]=WORD(m.size.Height);
        }
        return S_OK;
    }catch(...){return to_hresult();}
}
