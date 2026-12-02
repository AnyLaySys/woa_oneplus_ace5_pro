#include <windows.h>
#include <mferror.h>
#include <stdio.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Media.Capture.h>
#include <winrt/Windows.Media.Capture.Frames.h>
#include <winrt/Windows.Media.Devices.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.FileProperties.h>
#include "../uapi.h"
using namespace winrt;
using namespace Windows::Media::Capture;
using namespace Windows::Media::MediaProperties;

static ULONG HardwareState(bool requireOff) {
    HANDLE handle=CreateFileW(L"\\\\.\\qcom-cam",GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
    if(handle==INVALID_HANDLE_VALUE)throw hresult_error(HRESULT_FROM_WIN32(GetLastError()));
    QCAM_TRACE trace{};QCAM_FLASH_OPTIONS flash{};DWORD bytes=0;
    BOOL ok=DeviceIoControl(handle,QCAM_TRACE_QUERY,nullptr,0,&trace,sizeof(trace),&bytes,nullptr);
    if(ok)ok=DeviceIoControl(handle,QCAM_FLASH,nullptr,0,&flash,sizeof(flash),&bytes,nullptr);
    DWORD error=GetLastError();CloseHandle(handle);
    if(!ok)throw hresult_error(HRESULT_FROM_WIN32(error));
    printf("hardware mode=%u available=%u fault=%08x strobes=%u started=%llu\n",flash.Mode,flash.Available,flash.Fault,trace.StrobeCount,trace.StrobeStarted);fflush(stdout);
    if(requireOff&&(!flash.Available||flash.Mode!=QCAM_FLASH_OFF||flash.Fault))throw hresult_error(E_FAIL);
    return trace.StrobeCount;
}

int wmain(int argc,wchar_t **argv) {
    if(argc!=2)return 2;
    init_apartment();MediaCapture camera{nullptr};Windows::Media::Capture::Frames::MediaFrameReader reader{nullptr};const wchar_t *step=L"initialize";
    try {
        ULONG before=HardwareState(false);
        auto devices=Windows::Devices::Enumeration::DeviceInformation::FindAllAsync(Windows::Devices::Enumeration::DeviceClass::VideoCapture).get();hstring id;
        for(auto device:devices)if(wcsstr(device.Name().c_str(),L"IMX906"))id=device.Id();
        if(id.empty())throw hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        MediaCaptureInitializationSettings settings;settings.VideoDeviceId(id);settings.StreamingCaptureMode(StreamingCaptureMode::Video);settings.SharingMode(MediaCaptureSharingMode::ExclusiveControl);settings.MemoryPreference(MediaCaptureMemoryPreference::Cpu);
        camera=MediaCapture();camera.InitializeAsync(settings).get();
        auto controller=camera.VideoDeviceController();auto flash=controller.FlashControl();auto torch=controller.TorchControl();
        printf("flash supported=%d power=%d red_eye=%d enabled=%d auto=%d power_value=%.1f\n",flash.Supported(),flash.PowerSupported(),flash.RedEyeReductionSupported(),flash.Enabled(),flash.Auto(),flash.PowerPercent());
        printf("torch supported=%d power=%d enabled=%d power_value=%.1f\n",torch.Supported(),torch.PowerSupported(),torch.Enabled(),torch.PowerPercent());fflush(stdout);
        if(wcscmp(argv[1],L"probe")) {
            if(!flash.Supported()||!torch.Supported())throw hresult_error(E_NOTIMPL);
            step=L"start frame reader";
            for(auto const &entry:camera.FrameSources())if(entry.Value().Info().SourceKind()==Windows::Media::Capture::Frames::MediaFrameSourceKind::Color) {
                reader=camera.CreateFrameReaderAsync(entry.Value(),L"NV12").get();break;
            }
            if(!reader||reader.StartAsync().get()!=Windows::Media::Capture::Frames::MediaFrameReaderStartStatus::Success)throw hresult_error(E_FAIL);
            if(!wcscmp(argv[1],L"torch-close")) {
                step=L"torch close";torch.PowerPercent(20);torch.Enabled(true);Sleep(500);
                reader.StopAsync().get();reader.Close();reader=nullptr;
                camera.Close();camera=nullptr;HardwareState(true);printf("torch close success\n");return 0;
            }
            auto folder=Windows::Storage::StorageFolder::GetFolderFromPathAsync(argv[1]).get();
            step=L"torch on";torch.PowerPercent(20);torch.Enabled(true);Sleep(500);if(!torch.Enabled())throw hresult_error(E_FAIL);
            step=L"torch off";torch.Enabled(false);if(torch.Enabled())throw hresult_error(E_FAIL);
            for(auto width:{1280u,4096u}) {
                unsigned height=width==1280?720:3072;bool found=false;
                step=L"photo format";
                for(auto property:controller.GetAvailableMediaStreamProperties(MediaStreamType::Photo)) {
                    auto image=property.try_as<ImageEncodingProperties>();
                    auto video=property.try_as<VideoEncodingProperties>();
                    if((image&&image.Width()==width&&image.Height()==height)||(video&&video.Width()==width&&video.Height()==height)) {
                        controller.SetMediaStreamPropertiesAsync(MediaStreamType::Photo,property).get();found=true;break;
                    }
                }
                if(!found)throw hresult_error(MF_E_INVALIDMEDIATYPE);
                for(unsigned mode=0;mode<3;mode++) {
                    flash.Auto(mode==2);flash.PowerPercent(40);flash.Enabled(mode!=0);
                    wchar_t name[80];swprintf_s(name,L"%ux%u-%s.jpg",width,height,mode==0?L"off":mode==1?L"on":L"auto");
                    auto file=folder.CreateFileAsync(name,Windows::Storage::CreationCollisionOption::FailIfExists).get();
                    step=L"capture photo";camera.CapturePhotoToStorageFileAsync(ImageEncodingProperties::CreateJpeg(),file).get();
                    auto size=file.GetBasicPropertiesAsync().get().Size();
                    wprintf(L"photo=%s bytes=%llu enabled=%d auto=%d\n",name,size,flash.Enabled(),flash.Auto());fflush(stdout);
                    if(!size)throw hresult_error(E_FAIL);
                }
            }
            flash.Enabled(false);torch.Enabled(false);
            reader.StopAsync().get();reader.Close();reader=nullptr;
        }
        camera.Close();camera=nullptr;
        step=L"hardware release";ULONG after=HardwareState(wcscmp(argv[1],L"probe")!=0);
        if(wcscmp(argv[1],L"probe")&&after-before<2)throw hresult_error(E_FAIL);
        printf("success\n");return 0;
    } catch(hresult_error const &error) {
        wprintf(L"step=%s hr=%08x message=%s\n",step,(unsigned)error.code(),error.message().c_str());
        if(camera)try{camera.VideoDeviceController().TorchControl().Enabled(false);camera.VideoDeviceController().FlashControl().Enabled(false);}catch(...){}
        if(reader)try{reader.StopAsync().get();reader.Close();}catch(...){}
        if(camera)try{camera.Close();}catch(...){}
        return 1;
    }
}
