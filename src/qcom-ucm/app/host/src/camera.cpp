#include <windows.h>
#include <sddl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfvirtualcamera.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl.h>
#include <atomic>
#include <mutex>

using namespace Microsoft::WRL;
constexpr auto id=L"{AD215BD5-25B2-4972-A8F9-62B9CF5DC385}";
constexpr auto pipeName=LR"(\\.\pipe\USB.AD215BD5-25B2-4972-A8F9-62B9CF5DC385)";
constexpr DWORD size=640*480*3/2;
constexpr LONGLONG interval=10000000/30;
#define TRY(x) do{HRESULT hr_=(x);if(FAILED(hr_))return hr_;}while(0)

template<class T> struct Events:T {
    ComPtr<IMFMediaEventQueue> queue;
    STDMETHOD(GetEvent)(DWORD flags,IMFMediaEvent **event){return queue->GetEvent(flags,event);}
    STDMETHOD(BeginGetEvent)(IMFAsyncCallback *cb,IUnknown *state){return queue->BeginGetEvent(cb,state);}
    STDMETHOD(EndGetEvent)(IMFAsyncResult *result,IMFMediaEvent **event){return queue->EndGetEvent(result,event);}
    STDMETHOD(QueueEvent)(MediaEventType type,REFGUID guid,HRESULT status,const PROPVARIANT *v){return queue->QueueEventParamVar(type,guid,status,v);}
};

using StreamBase=RuntimeClass<RuntimeClassFlags<ClassicCom>,ChainInterfaces<IMFMediaStream2,IMFMediaStream,IMFMediaEventGenerator>>;
struct Stream final:Events<StreamBase> {
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFStreamDescriptor> descriptor;
    std::mutex lock;
    std::atomic<MF_STREAM_STATE> state{MF_STREAM_STATE_STOPPED};
    HANDLE pipe=INVALID_HANDLE_VALUE;

    ~Stream(){close();}
    void close(){
        if(pipe!=INVALID_HANDLE_VALUE){CloseHandle(pipe);pipe=INVALID_HANDLE_VALUE;}
    }
    STDMETHOD(GetMediaSource)(IMFMediaSource **out){std::lock_guard guard(lock);return source?source.CopyTo(out):MF_E_SHUTDOWN;}
    STDMETHOD(GetStreamDescriptor)(IMFStreamDescriptor **out){return descriptor.CopyTo(out);}
    STDMETHOD(SetStreamState)(MF_STREAM_STATE next){
        state=next;
        if(next!=MF_STREAM_STATE_RUNNING){std::lock_guard guard(lock);close();}
        return S_OK;
    }
    STDMETHOD(GetStreamState)(MF_STREAM_STATE *next){if(!next)return E_POINTER;*next=state;return S_OK;}
    STDMETHOD(RequestSample)(IUnknown *token){
        std::lock_guard guard(lock);
        if(!source)return MF_E_SHUTDOWN;
        if(state!=MF_STREAM_STATE_RUNNING)return MF_E_INVALIDREQUEST;
        if(pipe==INVALID_HANDLE_VALUE){
            pipe=CreateFileW(pipeName,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,SECURITY_SQOS_PRESENT|SECURITY_ANONYMOUS,nullptr);
            if(pipe==INVALID_HANDLE_VALUE)return HRESULT_FROM_WIN32(GetLastError());
        }
        DWORD count;
        BYTE request=1;
        if(!WriteFile(pipe,&request,1,&count,nullptr)){close();return MF_E_END_OF_STREAM;}
        ULONGLONG end=GetTickCount64()+6000;
        while(state==MF_STREAM_STATE_RUNNING){
            if(!PeekNamedPipe(pipe,nullptr,0,nullptr,&count,nullptr)||GetTickCount64()>=end){
                close();
                return MF_E_END_OF_STREAM;
            }
            if(count>=size)break;
            Sleep(1);
        }
        if(state!=MF_STREAM_STATE_RUNNING)return MF_E_INVALIDREQUEST;
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        TRY(MFCreateSample(&sample));
        TRY(MFCreateMemoryBuffer(size,&buffer));
        BYTE *data;
        TRY(buffer->Lock(&data,nullptr,nullptr));
        DWORD got=0;
        BOOL ok=ReadFile(pipe,data,size,&got,nullptr);
        buffer->Unlock();
        if(!ok||got!=size){close();return MF_E_END_OF_STREAM;}
        TRY(buffer->SetCurrentLength(size));
        TRY(sample->AddBuffer(buffer.Get()));
        TRY(sample->SetSampleTime(MFGetSystemTime()));
        TRY(sample->SetSampleDuration(interval));
        if(token)TRY(sample->SetUnknown(MFSampleExtension_Token,token));
        return queue->QueueEventParamUnk(MEMediaSample,GUID_NULL,S_OK,sample.Get());
    }
};

using SourceBase=RuntimeClass<RuntimeClassFlags<ClassicCom>,ChainInterfaces<IMFMediaSourceEx,IMFMediaSource,IMFMediaEventGenerator>,IMFGetService,IMFSampleAllocatorControl,IKsControl>;
struct Source final:Events<SourceBase> {
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFPresentationDescriptor> presentation;
    ComPtr<Stream> stream;
    bool announced=false;
    HRESULT init(IMFAttributes *activation){
        TRY(MFCreateEventQueue(&queue));
        TRY(MFCreateAttributes(&attributes,4));
        TRY(activation->CopyAllItems(attributes.Get()));
        TRY(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
        stream=Make<Stream>();
        if(!stream)return E_OUTOFMEMORY;
        TRY(MFCreateEventQueue(&stream->queue));
        ComPtr<IMFMediaType> type;
        TRY(MFCreateMediaType(&type));
        TRY(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
        TRY(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12));
        TRY(MFSetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,640,480));
        TRY(MFSetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,30,1));
        TRY(MFSetAttributeRatio(type.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1));
        TRY(type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
        TRY(type->SetUINT32(MF_MT_DEFAULT_STRIDE,640));
        TRY(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES,TRUE));
        TRY(type->SetUINT32(MF_MT_SAMPLE_SIZE,size));
        TRY(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,TRUE));
        auto &sd=stream->descriptor;
        TRY(MFCreateStreamDescriptor(0,1,type.GetAddressOf(),&sd));
        TRY(sd->SetUINT32(MF_DEVICESTREAM_STREAM_ID,0));
        TRY(sd->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY,PINNAME_VIDEO_CAPTURE));
        TRY(sd->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES,1));
        TRY(sd->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED,1));
        ComPtr<IMFMediaTypeHandler> handler;
        TRY(sd->GetMediaTypeHandler(&handler));
        TRY(handler->SetCurrentMediaType(type.Get()));
        TRY(MFCreatePresentationDescriptor(1,sd.GetAddressOf(),&presentation));
        TRY(presentation->SelectStream(0));
        stream->source=this;
        return S_OK;
    }
    STDMETHOD(GetCharacteristics)(DWORD *flags){if(!flags)return E_POINTER;*flags=MFMEDIASOURCE_IS_LIVE;return S_OK;}
    STDMETHOD(CreatePresentationDescriptor)(IMFPresentationDescriptor **out){return presentation->Clone(out);}
    STDMETHOD(GetSourceAttributes)(IMFAttributes **out){return attributes.CopyTo(out);}
    STDMETHOD(GetStreamAttributes)(DWORD index,IMFAttributes **out){return index?MF_E_INVALIDSTREAMNUMBER:stream->descriptor.CopyTo(out);}
    STDMETHOD(SetD3DManager)(IUnknown *){return S_OK;}
    STDMETHOD(GetService)(REFGUID,REFIID,void **){return MF_E_UNSUPPORTED_SERVICE;}
    STDMETHOD(SetDefaultAllocator)(DWORD,IUnknown *){return E_NOTIMPL;}
    STDMETHOD(GetAllocatorUsage)(DWORD index,DWORD *input,MFSampleAllocatorUsage *usage){
        if(index)return MF_E_INVALIDSTREAMNUMBER;
        if(!input||!usage)return E_POINTER;
        *input=0;*usage=MFSampleAllocatorUsage_UsesCustomAllocator;return S_OK;
    }
    STDMETHOD(KsProperty)(PKSPROPERTY,ULONG,LPVOID,ULONG,ULONG *){return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
    STDMETHOD(KsMethod)(PKSMETHOD,ULONG,LPVOID,ULONG,ULONG *){return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
    STDMETHOD(KsEvent)(PKSEVENT,ULONG,LPVOID,ULONG,ULONG *){return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
    STDMETHOD(Start)(IMFPresentationDescriptor *,const GUID *,const PROPVARIANT *){
        PROPVARIANT time={};
        time.vt=VT_I8;time.hVal.QuadPart=MFGetSystemTime();
        stream->state=MF_STREAM_STATE_RUNNING;
        TRY(queue->QueueEventParamUnk(announced?MEUpdatedStream:MENewStream,GUID_NULL,S_OK,stream.Get()));
        announced=true;
        TRY(stream->QueueEvent(MEStreamStarted,GUID_NULL,S_OK,&time));
        return QueueEvent(MESourceStarted,GUID_NULL,S_OK,&time);
    }
    STDMETHOD(Stop)(){
        stream->SetStreamState(MF_STREAM_STATE_STOPPED);
        TRY(stream->QueueEvent(MEStreamStopped,GUID_NULL,S_OK,nullptr));
        return QueueEvent(MESourceStopped,GUID_NULL,S_OK,nullptr);
    }
    STDMETHOD(Pause)(){return MF_E_INVALID_STATE_TRANSITION;}
    STDMETHOD(Shutdown)(){
        stream->state=MF_STREAM_STATE_STOPPED;
        std::lock_guard guard(stream->lock);
        stream->close();
        stream->source.Reset();
        stream->queue->Shutdown();
        return queue->Shutdown();
    }
};

struct Activation final:RuntimeClass<RuntimeClassFlags<ClassicCom>,ChainInterfaces<IMFActivate,IMFAttributes>> {
    ComPtr<IMFAttributes> attr;
    ComPtr<Source> source;
    STDMETHOD(ActivateObject)(REFIID iid,void **out){
        if(!source){
            auto next=Make<Source>();
            if(!next)return E_OUTOFMEMORY;
            TRY(next->init(attr.Get()));
            source=next;
        }
        return source.CopyTo(iid,out);
    }
    STDMETHOD(ShutdownObject)(){if(source)source->Shutdown();return DetachObject();}
    STDMETHOD(DetachObject)(){source.Reset();return S_OK;}
#define ATTR(name,params,values) STDMETHOD(name)params{return attr->name values;}
    ATTR(GetItem,(REFGUID k,PROPVARIANT *v),(k,v))
    ATTR(GetItemType,(REFGUID k,MF_ATTRIBUTE_TYPE *v),(k,v))
    ATTR(CompareItem,(REFGUID k,REFPROPVARIANT v,BOOL *b),(k,v,b))
    ATTR(Compare,(IMFAttributes *v,MF_ATTRIBUTES_MATCH_TYPE t,BOOL *b),(v,t,b))
    ATTR(GetUINT32,(REFGUID k,UINT32 *v),(k,v))
    ATTR(GetUINT64,(REFGUID k,UINT64 *v),(k,v))
    ATTR(GetDouble,(REFGUID k,double *v),(k,v))
    ATTR(GetGUID,(REFGUID k,GUID *v),(k,v))
    ATTR(GetStringLength,(REFGUID k,UINT32 *v),(k,v))
    ATTR(GetString,(REFGUID k,LPWSTR v,UINT32 n,UINT32 *len),(k,v,n,len))
    ATTR(GetAllocatedString,(REFGUID k,LPWSTR *v,UINT32 *n),(k,v,n))
    ATTR(GetBlobSize,(REFGUID k,UINT32 *v),(k,v))
    ATTR(GetBlob,(REFGUID k,BYTE *v,UINT32 n,UINT32 *len),(k,v,n,len))
    ATTR(GetAllocatedBlob,(REFGUID k,BYTE **v,UINT32 *n),(k,v,n))
    ATTR(GetUnknown,(REFGUID k,REFIID iid,void **v),(k,iid,v))
    ATTR(SetItem,(REFGUID k,REFPROPVARIANT v),(k,v))
    ATTR(DeleteItem,(REFGUID k),(k))
    ATTR(DeleteAllItems,(),())
    ATTR(SetUINT32,(REFGUID k,UINT32 v),(k,v))
    ATTR(SetUINT64,(REFGUID k,UINT64 v),(k,v))
    ATTR(SetDouble,(REFGUID k,double v),(k,v))
    ATTR(SetGUID,(REFGUID k,REFGUID v),(k,v))
    ATTR(SetString,(REFGUID k,LPCWSTR v),(k,v))
    ATTR(SetBlob,(REFGUID k,const BYTE *v,UINT32 n),(k,v,n))
    ATTR(SetUnknown,(REFGUID k,IUnknown *v),(k,v))
    ATTR(LockStore,(),())
    ATTR(UnlockStore,(),())
    ATTR(GetCount,(UINT32 *v),(v))
    ATTR(GetItemByIndex,(UINT32 i,GUID *k,PROPVARIANT *v),(i,k,v))
    ATTR(CopyAllItems,(IMFAttributes *v),(v))
};

struct Factory final:RuntimeClass<RuntimeClassFlags<ClassicCom>,IClassFactory> {
    STDMETHOD(CreateInstance)(IUnknown *outer,REFIID iid,void **out){
        if(outer)return CLASS_E_NOAGGREGATION;
        auto activation=Make<Activation>();
        if(!activation)return E_OUTOFMEMORY;
        TRY(MFCreateAttributes(&activation->attr,4));
        return activation.CopyTo(iid,out);
    }
    STDMETHOD(LockServer)(BOOL){return S_OK;}
};

#define API extern "C" __declspec(dllexport) HRESULT WINAPI
STDAPI DllGetClassObject(REFCLSID cls,REFIID iid,void **out){
    CLSID camera;
    TRY(CLSIDFromString(id,&camera));
    if(cls!=camera)return CLASS_E_CLASSNOTAVAILABLE;
    auto factory=Make<Factory>();
    return factory?factory.CopyTo(iid,out):E_OUTOFMEMORY;
}

struct Publisher {
    ComPtr<IMFVirtualCamera> camera;
    HANDLE pipe=INVALID_HANDLE_VALUE;
    bool connected=false;

    HRESULT start(PCWSTR name){
        PSECURITY_DESCRIPTOR sd;
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GRGW;;;LS)(A;;GRGW;;;SY)(A;;GA;;;OW)",SDDL_REVISION_1,&sd,nullptr))return HRESULT_FROM_WIN32(GetLastError());
        SECURITY_ATTRIBUTES sa={sizeof(sa),sd,FALSE};
        pipe=CreateNamedPipeW(pipeName,PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE|PIPE_NOWAIT|PIPE_REJECT_REMOTE_CLIENTS,1,size,1,0,&sa);
        DWORD error=GetLastError();
        LocalFree(sd);
        if(pipe==INVALID_HANDLE_VALUE)return HRESULT_FROM_WIN32(error);
        TRY(MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource,MFVirtualCameraLifetime_Session,
            MFVirtualCameraAccess_CurrentUser,name,id,nullptr,0,&camera));
        return camera->Start(nullptr);
    }
    ~Publisher(){
        if(pipe!=INVALID_HANDLE_VALUE)CloseHandle(pipe);
        if(camera){camera->Stop();camera->Remove();camera->Shutdown();}
    }
};

API OpenCamera(PCWSTR name,Publisher **out){
    TRY(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
    HRESULT hr=MFStartup(MF_VERSION);
    if(SUCCEEDED(hr)){
        auto p=new(std::nothrow) Publisher;
        hr=p?p->start(name):E_OUTOFMEMORY;
        if(SUCCEEDED(hr)){*out=p;return S_OK;}
        delete p;
        MFShutdown();
    }
    CoUninitialize();
    return hr;
}

API CameraRequest(Publisher *p){
    if(!p->connected){
        if(!ConnectNamedPipe(p->pipe,nullptr)){
            DWORD error=GetLastError();
            if(error==ERROR_PIPE_LISTENING)return S_FALSE;
            if(error==ERROR_NO_DATA){DisconnectNamedPipe(p->pipe);return S_FALSE;}
            if(error!=ERROR_PIPE_CONNECTED)return HRESULT_FROM_WIN32(error);
        }
        p->connected=true;
    }
    BYTE request;
    DWORD count;
    if(ReadFile(p->pipe,&request,1,&count,nullptr))return count?S_OK:S_FALSE;
    DWORD error=GetLastError();
    if(error==ERROR_NO_DATA)return S_FALSE;
    if(error!=ERROR_BROKEN_PIPE&&error!=ERROR_PIPE_NOT_CONNECTED)return HRESULT_FROM_WIN32(error);
    DisconnectNamedPipe(p->pipe);
    p->connected=false;
    return S_FALSE;
}

API SendFrame(Publisher *p,const BYTE *data,DWORD length){
    if(length!=size)return E_INVALIDARG;
    DWORD written;
    if(WriteFile(p->pipe,data,size,&written,nullptr))return written==size?S_OK:E_FAIL;
    DisconnectNamedPipe(p->pipe);
    p->connected=false;
    return S_FALSE;
}

API CloseCamera(Publisher *p){
    delete p;
    MFShutdown();
    CoUninitialize();
    return S_OK;
}

extern "C" IMAGE_DOS_HEADER __ImageBase;
static constexpr auto key=L"SOFTWARE\\Classes\\CLSID\\{AD215BD5-25B2-4972-A8F9-62B9CF5DC385}";

STDAPI DllRegisterServer(){
    WCHAR path[MAX_PATH];
    DWORD len=GetModuleFileNameW((HMODULE)&__ImageBase,path,MAX_PATH);
    if(!len||len>=MAX_PATH)return HRESULT_FROM_WIN32(GetLastError());
    HKEY cls;
    TRY(HRESULT_FROM_WIN32(RegCreateKeyExW(HKEY_LOCAL_MACHINE,key,0,nullptr,0,KEY_WRITE,nullptr,&cls,nullptr)));
    LONG status=RegSetKeyValueW(cls,L"InprocServer32",nullptr,REG_SZ,path,(len+1)*sizeof(WCHAR));
    if(!status)status=RegSetKeyValueW(cls,L"InprocServer32",L"ThreadingModel",REG_SZ,L"Both",sizeof(L"Both"));
    RegCloseKey(cls);
    return HRESULT_FROM_WIN32(status);
}

STDAPI DllUnregisterServer(){
    return HRESULT_FROM_WIN32(RegDeleteTreeW(HKEY_LOCAL_MACHINE,key));
}
