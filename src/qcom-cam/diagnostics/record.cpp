#include <windows.h>
#include <stdio.h>
#include <atomic>
#include <mutex>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Media.Capture.h>
#include <winrt/Windows.Media.Capture.Frames.h>
#include <winrt/Windows.Media.Devices.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Storage.h>
#include "../video-modes.h"
using namespace winrt;
using namespace Windows::Media::Capture;
using namespace Windows::Media::Capture::Frames;
using namespace Windows::Media::MediaProperties;
struct CaptureLifetime {
 MediaCapture Camera{nullptr}; MediaFrameReader Reader{nullptr};
 ~CaptureLifetime(){if(Reader)try{Reader.StopAsync().get();Reader.Close();}catch(...){} if(Camera)try{Camera.Close();}catch(...){} }
};
struct FrameStats {
 std::mutex Lock; unsigned Frames=0,Backwards=0,SteadyFrames=0; long long First=0,Last=0,MaxGap=0,SteadyFirst=0,SteadyLast=0,SteadyMaxGap=0; ULONGLONG Started=0,LastArrival=0;
 void Start(){std::lock_guard<std::mutex> guard(Lock);Started=GetTickCount64();}
 void Add(long long timestamp){std::lock_guard<std::mutex> guard(Lock);LastArrival=GetTickCount64();if(Frames){if(timestamp<=Last)Backwards++;else if(timestamp-Last>MaxGap)MaxGap=timestamp-Last;}else First=timestamp;Last=timestamp;Frames++;
  if(Started&&LastArrival-Started>=3000){if(SteadyFrames){if(timestamp-SteadyLast>SteadyMaxGap)SteadyMaxGap=timestamp-SteadyLast;}else SteadyFirst=timestamp;SteadyLast=timestamp;SteadyFrames++;}}
 void Print(){std::lock_guard<std::mutex> guard(Lock);printf("preview frames=%u fps=%.3f max_gap_ms=%.3f backwards=%u steady_frames=%u steady_fps=%.3f steady_max_gap_ms=%.3f silence_ms=%llu\n",Frames,Frames>1&&Last>First?(Frames-1)*1e7/(Last-First):0.,MaxGap/1e4,Backwards,SteadyFrames,SteadyFrames>1&&SteadyLast>SteadyFirst?(SteadyFrames-1)*1e7/(SteadyLast-SteadyFirst):0.,SteadyMaxGap/1e4,LastArrival?GetTickCount64()-LastArrival:0);}
 bool Valid(){std::lock_guard<std::mutex> guard(Lock);return Frames>=2&&!Backwards&&LastArrival&&GetTickCount64()-LastArrival<1000;}
};
static void SetFormat(MediaCapture const &camera,MediaStreamType stream,unsigned width,unsigned height,unsigned fps) {
 for(auto property:camera.VideoDeviceController().GetAvailableMediaStreamProperties(stream)) {
  auto v=property.try_as<VideoEncodingProperties>();
  if(v&&v.Width()==width&&v.Height()==height&&v.Subtype()==L"NV12"&&v.FrameRate().Numerator()==fps*v.FrameRate().Denominator()) {
   camera.VideoDeviceController().SetMediaStreamPropertiesAsync(stream,v).get();
   printf("selected stream=%d size=%ux%u fps=%u\n",(int)stream,width,height,fps);return;
  }
 }
 throw hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
}
int wmain(int argc,wchar_t **argv) {
 if(argc!=2&&argc!=3&&argc!=4&&argc!=7&&argc!=9&&argc!=10&&argc!=11)return 2;
 bool cpu=argc==11&&!wcscmp(argv[10],L"cpu");
 if(argc==11&&!cpu)return 2;
 bool av=argc>2&&!wcscmp(argv[2],L"av"),previewOnly=argc>2&&!wcscmp(argv[2],L"preview");
 if(argc>2&&!av&&!previewOnly&&wcscmp(argv[2],L"video"))return 2;
 unsigned seconds=argc>3?_wtoi(argv[3]):12,width=argc>6?_wtoi(argv[4]):1280,height=argc>6?_wtoi(argv[5]):720,fps=argc>6?_wtoi(argv[6]):60;
 unsigned pw=argc>8?_wtoi(argv[7]):width,ph=argc>8?_wtoi(argv[8]):height,pf=argc>9?_wtoi(argv[9]):pw*ph>3840*2160?15:pw*ph>1920*1080?30:fps;
 if(!seconds||seconds>600||!CamVideoDimensionsSupported(width,height)||!CamVideoDimensionsSupported(pw,ph)||(fps!=15&&fps!=30&&fps!=60)||(pf!=15&&pf!=30&&pf!=60))return 2;
 setvbuf(stdout,nullptr,_IONBF,0);init_apartment();const wchar_t *step=L"init";std::atomic<unsigned> failed{0};FrameStats stats;CaptureLifetime lifetime;
 try {
  auto devices=Windows::Devices::Enumeration::DeviceInformation::FindAllAsync(Windows::Devices::Enumeration::DeviceClass::VideoCapture).get();hstring id;
  for(auto d:devices){wprintf(L"device=%s\n",d.Name().c_str());if(wcsstr(d.Name().c_str(),L"IMX906"))id=d.Id();}
  if(id.empty())throw hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
  MediaCaptureInitializationSettings settings;settings.VideoDeviceId(id);settings.StreamingCaptureMode(av?StreamingCaptureMode::AudioAndVideo:StreamingCaptureMode::Video);settings.SharingMode(MediaCaptureSharingMode::ExclusiveControl);
  if(cpu)settings.MemoryPreference(MediaCaptureMemoryPreference::Cpu);
  printf("memory=%s\n",cpu?"cpu":"auto");
  MediaCapture camera;lifetime.Camera=camera;auto failure=camera.Failed(auto_revoke,[&failed](auto const&,auto const&args){failed.store(args.Code());wprintf(L"failed=%08x %s\n",args.Code(),args.Message().c_str());});step=L"Initialize";camera.InitializeAsync(settings).get();
  step=L"SetFormat";if(!previewOnly)SetFormat(camera,MediaStreamType::VideoRecord,width,height,fps);SetFormat(camera,MediaStreamType::VideoPreview,pw,ph,pf);
  step=L"PreviewReader";
  for(auto const &entry:camera.FrameSources())if(entry.Value().Info().SourceKind()==MediaFrameSourceKind::Color&&entry.Value().Info().MediaStreamType()==MediaStreamType::VideoPreview){lifetime.Reader=camera.CreateFrameReaderAsync(entry.Value(),L"NV12").get();break;}
  if(!lifetime.Reader)throw hresult_error(E_NOTIMPL);
  auto arrival=lifetime.Reader.FrameArrived(auto_revoke,[&](auto const &reader,auto const&){try{auto frame=reader.TryAcquireLatestFrame();if(frame){auto timestamp=frame.SystemRelativeTime();if(timestamp)stats.Add(timestamp.Value().count());frame.Close();}}catch(hresult_error const&e){failed.store((unsigned)e.code());}});
  if(lifetime.Reader.StartAsync().get()!=MediaFrameReaderStartStatus::Success)throw hresult_error(E_FAIL);
  LowLagMediaRecording record{nullptr};
  if(!previewOnly){
   auto profile=MediaEncodingProfile::CreateMp4(VideoEncodingQuality::HD1080p);if(!av)profile.Audio(nullptr);auto v=profile.Video();v.Width(width);v.Height(height);v.FrameRate().Numerator(fps);v.FrameRate().Denominator(1);v.Bitrate(width*height>1920*1080?40000000:16000000);
   auto folder=Windows::Storage::StorageFolder::GetFolderFromPathAsync(argv[1]).get();auto file=folder.CreateFileAsync(L"record.mp4",Windows::Storage::CreationCollisionOption::GenerateUniqueName).get();
   step=L"Prepare";wprintf(L"prepare %s\n",file.Path().c_str());record=camera.PrepareLowLagRecordToStorageFileAsync(profile,file).get();step=L"Start";record.StartAsync().get();
  }
  auto started=GetTickCount64();stats.Start();printf("started seconds=%u\n",seconds);
  for(unsigned tick=0;tick<seconds*10&&!failed.load();tick++){Sleep(100);if(tick%10==9){printf("elapsed_ms=%llu ",GetTickCount64()-started);stats.Print();}}
  bool flowing=stats.Valid();if(record){step=L"Stop";record.StopAsync().get();step=L"Finish";record.FinishAsync().get();}
  step=L"StopPreview";lifetime.Reader.StopAsync().get();arrival.revoke();lifetime.Reader.Close();lifetime.Reader=nullptr;camera.Close();lifetime.Camera=nullptr;
  stats.Print();if(failed.load()){printf("recording-failed=%08x\n",failed.load());return 1;}if(!flowing)return 1;printf("success elapsed_ms=%llu\n",GetTickCount64()-started);return 0;
 } catch(hresult_error const &e) {wprintf(L"step=%s hr=%08x message=%s\n",step,(unsigned)e.code(),e.message().c_str());return 1;}
}
