#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>
#include <string>
#include "../video-modes.h"
using Microsoft::WRL::ComPtr;
static const DWORD VideoStream=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),AllStreams=static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
struct Source {ComPtr<IMFMediaSource> source;ComPtr<IMFSourceReader> reader;~Source(){reader.Reset();if(source)source->Shutdown();}};
static void Check(HRESULT hr){if(FAILED(hr))throw hr;}
static bool Mode(IMFActivate *activation,unsigned w,unsigned h,const wchar_t *root){
 const char *step="activate";Source s;
 try {
  Check(activation->ActivateObject(IID_PPV_ARGS(&s.source)));step="reader";
  ComPtr<IMFAttributes> attrs;Check(MFCreateAttributes(&attrs,2));Check(attrs->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS,TRUE));
  Check(MFCreateSourceReaderFromMediaSource(s.source.Get(),attrs.Get(),&s.reader));
  Check(s.reader->SetStreamSelection(AllStreams,FALSE));Check(s.reader->SetStreamSelection(VideoStream,TRUE));
  ComPtr<IMFMediaType> selected;unsigned formats=0;
  for(DWORD i=0;;i++){ComPtr<IMFMediaType> type;HRESULT hr=s.reader->GetNativeMediaType(VideoStream,i,&type);if(hr==MF_E_NO_MORE_TYPES)break;Check(hr);GUID subtype{};UINT32 tw=0,th=0,n=0,d=0;Check(type->GetGUID(MF_MT_SUBTYPE,&subtype));Check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&tw,&th));MFGetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,&n,&d);formats++;
   if(w==1280&&h==720)printf("native size=%ux%u fps=%u/%u nv12=%d\n",tw,th,n,d,subtype==MFVideoFormat_NV12);
   if(!CamVideoDimensionsSupported(tw,th))throw MF_E_INVALIDMEDIATYPE;
   if(tw==w&&th==h&&subtype==MFVideoFormat_NV12&&(!selected||(n==15*d&&w*h>1920*1080)))selected=type;
  }
  if(!selected)throw MF_E_INVALIDMEDIATYPE;step="set-format";Check(s.reader->SetCurrentMediaType(VideoStream,nullptr,selected.Get()));
  unsigned frames=0;LONGLONG first=0,last=0;std::vector<BYTE> pixels;
  step="read";
  for(unsigned tries=0;frames<16&&tries<160;tries++){DWORD stream=0,flags=0;LONGLONG timestamp=0;ComPtr<IMFSample> sample;Check(s.reader->ReadSample(VideoStream,0,&stream,&flags,&timestamp,&sample));if(flags&MF_SOURCE_READERF_ERROR)throw E_FAIL;if(!sample)continue;
   ComPtr<IMFMediaBuffer> buffer;Check(sample->ConvertToContiguousBuffer(&buffer));BYTE *p=nullptr;DWORD max=0,bytes=0;Check(buffer->Lock(&p,&max,&bytes));bool valid=bytes==w*h*3/2;if(valid)pixels.assign(p,p+bytes);buffer->Unlock();if(!valid)throw E_UNEXPECTED;
   if(frames&&timestamp<=last)throw E_UNEXPECTED;if(!frames)first=timestamp;last=timestamp;frames++;
  }
  if(frames!=16)throw E_FAIL;
  wchar_t path[1024];swprintf(path,1024,L"%s\\mf-%ux%u.nv12",root,w,h);FILE *file=nullptr;_wfopen_s(&file,path,L"wb");if(!file)throw E_FAIL;bool saved=fwrite(pixels.data(),1,pixels.size(),file)==pixels.size();fclose(file);if(!saved)throw E_FAIL;
  printf("MF mode=%ux%u ok=1 frames=%u bytes=%zu native_types=%u fps=%.4f\n",w,h,frames,pixels.size(),formats,15e7/(last-first));return true;
 }catch(HRESULT hr){printf("MF mode=%ux%u step=%s hr=%08lx\n",w,h,step,(unsigned long)hr);return false;}
}
int wmain(int argc,wchar_t **argv){if(argc!=2)return 2;setvbuf(stdout,nullptr,_IONBF,0);HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(FAILED(hr))return 1;hr=MFStartup(MF_VERSION);if(FAILED(hr)){CoUninitialize();return 1;}bool ok=false;
 try {ComPtr<IMFAttributes> a;Check(MFCreateAttributes(&a,1));Check(a->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));IMFActivate **devices=nullptr;UINT32 count=0;Check(MFEnumDeviceSources(a.Get(),&devices,&count));ComPtr<IMFActivate> chosen;
  for(UINT32 i=0;i<count;i++){WCHAR *name=nullptr;UINT32 n=0;if(SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,&name,&n))){wprintf(L"device=%s\n",name);if(wcsstr(name,L"IMX906"))chosen=devices[i];CoTaskMemFree(name);}devices[i]->Release();}CoTaskMemFree(devices);if(!chosen)throw E_FAIL;
  ok=true;for(auto const &m:QcamVideoDimensions){if(!Mode(chosen.Get(),m[0],m[1],argv[1])){ok=false;break;}chosen->ShutdownObject();chosen->DetachObject();}
 }catch(HRESULT h){printf("setup hr=%08lx\n",(unsigned long)h);}
 MFShutdown();CoUninitialize();return ok?0:1;
}
