#include <windows.h>

extern "C" const IMAGE_LOAD_CONFIG_DIRECTORY64 _load_config_used=[](){IMAGE_LOAD_CONFIG_DIRECTORY64 data{};data.Size=sizeof(data);return data;}();
static INIT_ONCE once=INIT_ONCE_STATIC_INIT;
static HMODULE decoder;
static BOOL WINAPI Load(PINIT_ONCE,PVOID,PVOID *) {
 HMODULE self=nullptr;WCHAR path[MAX_PATH];
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)Load,&self))return FALSE;
 DWORD count=GetModuleFileNameW(self,path,MAX_PATH);if(!count||count>=MAX_PATH)return FALSE;
 while(count&&path[count-1]!=L'\\')count--;
 constexpr WCHAR name[]=L"a830_decoder_arm64.dll";
 if(!count||count+sizeof(name)/sizeof(*name)>MAX_PATH)return FALSE;
 lstrcpyW(path+count,name);
 decoder=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
 return decoder!=nullptr;
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid,REFIID iid,void **out) {
 if(!InitOnceExecuteOnce(&once,Load,nullptr,nullptr))return HRESULT_FROM_WIN32(GetLastError());
 auto call=(HRESULT(WINAPI *)(REFCLSID,REFIID,void **))GetProcAddress(decoder,"DllGetClassObject");
 return call?call(clsid,iid,out):HRESULT_FROM_WIN32(GetLastError());
}
extern "C" HRESULT WINAPI DllCanUnloadNow(){return S_FALSE;}
