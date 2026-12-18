#include "common.h"
struct _WINIBIO_SENSOR_CONTEXT {
    OVERLAPPED io;
    WINBIO_CAPTURE_PARAMETERS input;
    union { alignas(8) BYTE output[JFP_CAPTURE_SIZE]; JFP_VENDOR_BIR sample; };
    bool active,ready;
};
static HRESULT WINAPI Attach(Pipe p){
    if(!p || p->SensorContext || !p->SensorHandle || p->SensorHandle==INVALID_HANDLE_VALUE)return E_INVALIDARG;
    auto c=(PWINIBIO_SENSOR_CONTEXT)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(_WINIBIO_SENSOR_CONTEXT));
    if(!c)return E_OUTOFMEMORY;
    c->io.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!c->io.hEvent){HeapFree(GetProcessHeap(),0,c);return E_FAIL;}
    p->SensorContext=c;
    return S_OK;
}
static HRESULT WINAPI Cancel(Pipe p){
    if(!p || !p->SensorContext)return E_INVALIDARG;
    if(!CancelIoEx(p->SensorHandle,&p->SensorContext->io)){
        DWORD e=GetLastError();
        if(e!=ERROR_NOT_FOUND)return HRESULT_FROM_WIN32(e);
    }
    return S_OK;
}
static HRESULT WINAPI Clear(Pipe p){
    if(!p || !p->SensorContext)return E_INVALIDARG;
    auto c=p->SensorContext;
    if(c->active){
        Cancel(p);
        DWORD bytes;
        GetOverlappedResult(p->SensorHandle,&c->io,&bytes,TRUE);
        c->active=false;
    }
    SecureZeroMemory(c->output,sizeof(c->output));
    c->ready=false;
    return S_OK;
}
static HRESULT WINAPI Detach(Pipe p){
    if(FAILED(Clear(p)))return E_INVALIDARG;
    CloseHandle(p->SensorContext->io.hEvent);
    HeapFree(GetProcessHeap(),0,p->SensorContext);
    p->SensorContext=nullptr;
    return S_OK;
}
static HRESULT WINAPI Status(Pipe p,PWINBIO_SENSOR_STATUS s){
    if(!p || !p->SensorContext || !s)return E_INVALIDARG;
    *s=WINBIO_SENSOR_STATUS_UNKNOWN;
    WINBIO_DIAGNOSTICS d={};
    OVERLAPPED o={};
    o.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!o.hEvent)return HRESULT_FROM_WIN32(GetLastError());
    DWORD n=0;
    BOOL ok=DeviceIoControl(p->SensorHandle,IOCTL_BIOMETRIC_GET_SENSOR_STATUS,nullptr,0,&d,sizeof(d),&n,&o);
    if(!ok && GetLastError()==ERROR_IO_PENDING)ok=GetOverlappedResult(p->SensorHandle,&o,&n,TRUE);
    CloseHandle(o.hEvent);
    if(!ok || n!=sizeof(d) || d.PayloadSize!=n)return WINBIO_E_SENSOR_UNAVAILABLE;
    *s=d.SensorStatus;
    return d.WinBioHresult;
}
static HRESULT WINAPI Start(Pipe p,WINBIO_BIR_PURPOSE purpose,LPOVERLAPPED *result){
    if(!result || !p || !p->SensorContext)return E_INVALIDARG;
    *result=nullptr;
    auto c=p->SensorContext;
    if(c->active)return HRESULT_FROM_WIN32(ERROR_BUSY);
    Clear(p);
    HANDLE event=c->io.hEvent;
    c->io={};c->io.hEvent=event;
    ResetEvent(event);
    auto &in=c->input;
    in.PayloadSize=sizeof(in);in.Purpose=purpose;
    in.Flags=WINBIO_DATA_FLAG_RAW;
    in.VendorFormat=JfpPanelFormat;
    DWORD n=0;
    BOOL ok=DeviceIoControl(p->SensorHandle,IOCTL_BIOMETRIC_CAPTURE_DATA,&in,sizeof(in),
        c->output,sizeof(c->output),&n,&c->io);
    if(!ok && GetLastError()!=ERROR_IO_PENDING)return HRESULT_FROM_WIN32(GetLastError());
    c->active=true;
    *result=&c->io;
    return S_OK;
}
static HRESULT WINAPI Finish(Pipe p,PWINBIO_REJECT_DETAIL reject){
    if(!p || !p->SensorContext || !reject || !p->SensorContext->active)return E_INVALIDARG;
    auto c=p->SensorContext;
    *reject=0;
    DWORD n=0;
    BOOL ok=GetOverlappedResult(p->SensorHandle,&c->io,&n,TRUE);
    DWORD e=GetLastError();
    c->active=false;
    auto out=(PWINBIO_CAPTURE_DATA)c->output;
    auto &b=c->sample;
    if(ok && n==sizeof(*out) && out->PayloadSize==n && out->WinBioHresult==WINBIO_E_BAD_CAPTURE &&
       out->SensorStatus==WINBIO_SENSOR_REJECT && !out->CaptureData.Size){
        Clear(p);
        *reject=WINBIO_FP_POOR_QUALITY;
        return WINBIO_E_BAD_CAPTURE;
    }
    if(!ok || n!=sizeof(c->output) || out->PayloadSize!=n || out->WinBioHresult!=S_OK ||
       out->SensorStatus!=WINBIO_SENSOR_ACCEPT || out->CaptureData.Size!=sizeof(b)){
        Clear(p);
        if(!ok && e==ERROR_OPERATION_ABORTED)return WINBIO_E_CANCELED;
        if(!ok && e==ERROR_SEM_TIMEOUT)return WINBIO_E_SENSOR_UNAVAILABLE;
        return ok?WINBIO_E_SENSOR_UNAVAILABLE:HRESULT_FROM_WIN32(e);
    }
    memmove(&b,out->CaptureData.Data,sizeof(b));
    SecureZeroMemory(c->output+sizeof(b),sizeof(c->output)-sizeof(b));
    if(!ValidHeader(b,c->input.Purpose) || b.Bir.StandardDataBlock.Size || b.Bir.SignatureBlock.Size){
        Clear(p);return E_UNEXPECTED;
    }
    c->ready=true;
    return S_OK;
}
static HRESULT WINAPI Push(Pipe p,WINBIO_BIR_PURPOSE purpose,WINBIO_BIR_DATA_FLAGS flags,PWINBIO_REJECT_DETAIL detail){
    if(!p || !p->SensorContext || !detail || !p->EngineInterface || !p->EngineInterface->AcceptSampleData)return E_INVALIDARG;
    auto c=p->SensorContext;
    if(!c->ready || purpose!=c->input.Purpose || (flags & ~(WINBIO_DATA_FLAG_RAW|WINBIO_DATA_FLAG_OPTION_MASK_PRESENT))!=0)return E_INVALIDARG;
    return p->EngineInterface->AcceptSampleData(p,&c->sample.Bir,sizeof(c->sample),purpose,detail);
}
HRESULT WINAPI WbioQuerySensorInterface(PWINBIO_SENSOR_INTERFACE *out){
    if(!out)return E_POINTER;
    static WINBIO_SENSOR_INTERFACE api=[]{
        WINBIO_SENSOR_INTERFACE a={};
        a.Version=WINBIO_SENSOR_INTERFACE_VERSION_1;
        a.Type=WINBIO_ADAPTER_TYPE_SENSOR;
        a.Size=offsetof(WINBIO_SENSOR_INTERFACE,NotifyPowerChange);
        a.AdapterId={0x945e1732,0xa9cd,0x4a22,{0xb7,0x04,0x44,0x92,0xcc,0x9a,0x25,0x10}};
        a.Attach=Attach;a.Detach=Detach;a.ClearContext=Clear;a.QueryStatus=Status;
        a.Reset=Clear;
        a.SetMode=[](Pipe,WINBIO_SENSOR_MODE m){return m==WINBIO_SENSOR_BASIC_MODE?S_OK:E_NOTIMPL;};
        a.SetIndicatorStatus=[](Pipe,WINBIO_INDICATOR_STATUS){return E_NOTIMPL;};
        a.GetIndicatorStatus=[](Pipe,PWINBIO_INDICATOR_STATUS){return E_NOTIMPL;};
        a.StartCapture=Start;a.FinishCapture=Finish;a.Cancel=Cancel;a.PushDataToEngine=Push;
        a.ExportSensorData=[](Pipe,PWINBIO_BIR*,PSIZE_T){return E_ACCESSDENIED;};
        a.ControlUnit=Control;a.ControlUnitPrivileged=Control;
        return a;
    }();
    *out=&api;
    return S_OK;
}
