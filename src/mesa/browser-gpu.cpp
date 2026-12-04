#include <windows.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <filesystem>
#include <cstdio>
#include <regex>
#include <string>

using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;

static void check(HRESULT result){if(FAILED(result))throw result;}
static bool browser(const fs::path &path){auto name=path.filename().wstring();return !_wcsicmp(name.c_str(),L"chrome.exe") || !_wcsicmp(name.c_str(),L"msedge.exe");}
static std::wstring arguments(const std::wstring &value){static const std::wregex angle(LR"((^|\s)--use-angle(?:=\S+)?)");return L"--use-angle=vulkan "+std::regex_replace(value,angle,L"$1");}

static unsigned shortcuts(const fs::path &root){
 unsigned changed=0;std::error_code error;
 for(fs::recursive_directory_iterator at(root,fs::directory_options::skip_permission_denied,error),end;at!=end;at.increment(error)){
  if(at->path().extension()!=L".lnk")continue;
  ComPtr<IShellLinkW> link;check(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)));
  ComPtr<IPersistFile> file;check(link.As(&file));
  if(FAILED(file->Load(at->path().c_str(),STGM_READWRITE)))continue;
  wchar_t target[32768],value[32768];check(link->GetPath(target,32768,nullptr,SLGP_RAWPATH));
  if(!browser(target))continue;
  check(link->GetArguments(value,32768));check(link->SetArguments(arguments(value).c_str()));check(file->Save(nullptr,TRUE));
  ++changed;
 }
 return changed;
}

static void command(const wchar_t *id){
 std::wstring key=L"Software\\Classes\\";key+=id;key+=L"\\shell\\open\\command";
 wchar_t value[32768];DWORD bytes=sizeof(value);
 LSTATUS result=RegGetValueW(HKEY_CURRENT_USER,key.c_str(),nullptr,RRF_RT_REG_SZ,nullptr,value,&bytes);
 if(result==ERROR_FILE_NOT_FOUND){bytes=sizeof(value);result=RegGetValueW(HKEY_LOCAL_MACHINE,key.c_str(),nullptr,RRF_RT_REG_SZ,nullptr,value,&bytes);}
 if(result==ERROR_FILE_NOT_FOUND)return;check(HRESULT_FROM_WIN32(result));
 std::wstring text=value;auto end=text.find(L'"',1);
 if(text.empty() || text.front()!=L'"' || end==std::wstring::npos || !browser(text.substr(1,end-1)))throw E_INVALIDARG;
 text=text.substr(0,end+1)+L" "+arguments(text.substr(end+1));
 HKEY handle;check(HRESULT_FROM_WIN32(RegCreateKeyExW(HKEY_CURRENT_USER,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&handle,nullptr)));
 result=RegSetValueExW(handle,nullptr,0,REG_SZ,reinterpret_cast<const BYTE *>(text.c_str()),static_cast<DWORD>((text.size()+1)*sizeof(wchar_t)));RegCloseKey(handle);check(HRESULT_FROM_WIN32(result));
 wprintf(L"%ls: ANGLE Vulkan configured\n",id);
}

int wmain(){
 HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(initialized))return 1;
 int result=0;
 try{
  unsigned changed=0;
  for(const KNOWNFOLDERID *id:{&FOLDERID_Desktop,&FOLDERID_PublicDesktop,&FOLDERID_Programs,&FOLDERID_CommonPrograms,&FOLDERID_RoamingAppData}){
   PWSTR value;check(SHGetKnownFolderPath(*id,0,nullptr,&value));fs::path root=value;CoTaskMemFree(value);
   if(id==&FOLDERID_RoamingAppData)root/=L"Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar";
   changed+=shortcuts(root);
  }
  command(L"ChromeBHTML");command(L"MSEdgeHTM");wprintf(L"%u browser shortcuts configured; restart browsers to apply.\n",changed);
 }catch(HRESULT error){fwprintf(stderr,L"Configuration failed: 0x%08lX\n",static_cast<unsigned long>(error));result=1;}
 catch(const std::exception &error){fprintf(stderr,"Configuration failed: %s\n",error.what());result=1;}
 CoUninitialize();return result;
}
