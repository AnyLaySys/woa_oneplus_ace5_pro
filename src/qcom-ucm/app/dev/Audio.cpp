#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
#define CHECK(call) do{HRESULT hr=(call);if(FAILED(hr))return hr;}while(0)

static HRESULT Play(const BYTE *data)
{
    static thread_local ComPtr<IAudioClient> client;
    static thread_local ComPtr<IAudioRenderClient> render;
    static thread_local UINT32 capacity;
    static thread_local bool running;
    if(!data){
        render.Reset();
        client.Reset();
        return S_OK;
    }
    if(!client){
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        CHECK(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)));
        CHECK(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&device));
        CHECK(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf())));
        WAVEFORMATEX format={WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        CHECK(client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,1200000,0,&format,nullptr));
        CHECK(client->GetBufferSize(&capacity));
        CHECK(client->GetService(IID_PPV_ARGS(&render)));
        running=false;
    }
    UINT32 queued;
    CHECK(client->GetCurrentPadding(&queued));
    constexpr UINT32 prebuffer=48*18;
    UINT32 left=480;
    if(queued+left>capacity)return S_OK;
    while(left){
        UINT32 frames=running?left:min(left,prebuffer-queued);
        BYTE *buffer;
        CHECK(render->GetBuffer(frames,&buffer));
        CopyMemory(buffer,data,frames*4);
        CHECK(render->ReleaseBuffer(frames,0));
        data+=frames*4;
        left-=frames;
        queued+=frames;
        if(!running&&queued==prebuffer){
            CHECK(client->Start());
            running=true;
        }
    }
    return S_OK;
}

static MMRESULT Record(BYTE *data)
{
    static thread_local HWAVEIN in;
    static thread_local WAVEHDR queue[6];
    static thread_local short samples[6][480][2];
    static thread_local unsigned index;
    static thread_local bool primed;
    if(!data){
        if(in){
            waveInReset(in);
            for(auto &h:queue)if(h.dwFlags&WHDR_PREPARED)waveInUnprepareHeader(in,&h,sizeof(h));
            waveInClose(in);
            in=nullptr;
        }
        return 0;
    }
    if(!in){
        WAVEFORMATEX format={WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        MMRESULT err=waveInOpen(&in,WAVE_MAPPER,&format,0,0,0);
        if(err)return err;
        index=0;
        primed=false;
        for(auto &h:queue){
            h={reinterpret_cast<char*>(samples[&h-queue]),sizeof(samples[0])};
            if((err=waveInPrepareHeader(in,&h,sizeof(h))))return err;
            if((err=waveInAddBuffer(in,&h,sizeof(h))))return err;
        }
        if((err=waveInStart(in)))return err;
    }
    auto &h=queue[index];
    if(h.dwFlags&WHDR_INQUEUE)primed=false;
    if(!primed)primed=!(queue[(index+2)%_countof(queue)].dwFlags&WHDR_INQUEUE);
    ZeroMemory(data,960);
    if(!primed)return 0;
    for(unsigned i=0;i<h.dwBytesRecorded/4;i++){
        auto &frame=samples[index][i];
        reinterpret_cast<short*>(data)[i]=static_cast<short>((frame[0]+frame[1])/2);
    }
    index=(index+1)%_countof(queue);
    return waveInAddBuffer(in,&h,sizeof(h));
}

extern "C" __declspec(dllexport) HRESULT Audio(const BYTE *play,BYTE *record)
{
    static thread_local bool active;
    if(active!=bool(play||record)){
        active=!active;
        if(active)timeBeginPeriod(1);
        else timeEndPeriod(1);
    }
    CHECK(Play(play));
    return HRESULT_FROM_WIN32(Record(record));
}
