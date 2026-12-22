#define UNICODE
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <setupapi.h>
#include <newdev.h>
#include <devguid.h>
#include <netcon.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
constexpr auto root=L"SYSTEM\\CurrentControlSet\\Control\\USBFN";
constexpr auto name=L"USB CDC-NCM";

static bool Install(HDEVINFO set,GUID &id,PCWSTR inf)
{
    SP_DEVINFO_DATA dev={sizeof(dev)};
    SP_DEVINSTALL_PARAMS_W params={sizeof(params)};
    SP_DRVINFO_DATA_W driver={sizeof(driver)};
    const WCHAR hardware[]=L"root\\tap0901\0";
    if(!SetupDiCreateDeviceInfoW(set,L"Net",&GUID_DEVCLASS_NET,name,NULL,DICD_GENERATE_ID,&dev)||
       !SetupDiSetDeviceRegistryPropertyW(set,&dev,SPDRP_HARDWAREID,(BYTE*)hardware,sizeof(hardware))||
       !SetupDiGetDeviceInstallParamsW(set,&dev,&params))return false;
    params.Flags|=DI_ENUMSINGLEINF|DI_QUIETINSTALL;
    DWORD n=GetFullPathNameW(inf,MAX_PATH,params.DriverPath,NULL);
    if(!n||n>=MAX_PATH||!SetupDiSetDeviceInstallParamsW(set,&dev,&params)||
       !SetupDiBuildDriverInfoList(set,&dev,SPDIT_COMPATDRIVER)||
       !SetupDiEnumDriverInfoW(set,&dev,SPDIT_COMPATDRIVER,0,&driver)||
       !SetupDiCallClassInstaller(DIF_REGISTERDEVICE,set,&dev))return false;
    if(DiInstallDevice(NULL,set,&dev,&driver,0,NULL)){
        HKEY key=SetupDiOpenDevRegKey(set,&dev,DICS_FLAG_GLOBAL,0,DIREG_DRV,KEY_READ);
        if(key!=INVALID_HANDLE_VALUE){
            WCHAR guid[39];
            DWORD size=sizeof(guid);
            LONG status=RegGetValueW(key,NULL,L"NetCfgInstanceId",RRF_RT_REG_SZ,NULL,guid,&size);
            RegCloseKey(key);
            if(!status&&SUCCEEDED(CLSIDFromString(guid,&id)))return true;
        }
    }
    SetupDiCallClassInstaller(DIF_REMOVE,set,&dev);
    return false;
}

static bool Adapter(GUID &id,PCWSTR inf)
{
    WCHAR path[51];
    DWORD size=sizeof(path);
    MIB_IF_ROW2 row={};
    if(!RegGetValueW(HKEY_LOCAL_MACHINE,root,L"Tap",RRF_RT_REG_SZ,NULL,path,&size)&&wcslen(path)==50){
        path[46]=0;
        if(SUCCEEDED(CLSIDFromString(path+8,&id))&&!ConvertInterfaceGuidToLuid(&id,&row.InterfaceLuid)&&
           !GetIfEntry2(&row)&&!wcsncmp(row.Description,L"TAP-Windows Adapter V9",22))return true;
    }
    HDEVINFO set=SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_NET,NULL);
    if(set==INVALID_HANDLE_VALUE)return false;
    bool ok=Install(set,id,inf);
    SetupDiDestroyDeviceInfoList(set);
    if(!ok)return false;
    wcscpy_s(path,L"\\Device\\");
    StringFromGUID2(id,path+8,39);
    wcscat_s(path,L".tap");
    return !RegSetKeyValueW(HKEY_LOCAL_MACHINE,root,L"Tap",REG_SZ,path,sizeof(path));
}

#define CHECK(x) if(FAILED(x))return false

static bool Share(GUID tap,GUID uplink)
{
    ComPtr<INetSharingManager> manager;
    ComPtr<INetSharingEveryConnectionCollection> all;
    ComPtr<IUnknown> unknown;
    ComPtr<IEnumVARIANT> items;
    CHECK(CoCreateInstance(__uuidof(NetSharingManager),NULL,CLSCTX_ALL,IID_PPV_ARGS(&manager)));
    CHECK(manager->get_EnumEveryConnection(&all));
    CHECK(all->get__NewEnum(&unknown));
    CHECK(unknown.As(&items));
    ComPtr<INetSharingConfiguration> source,target,old;
    VARIANT item;
    bool shared=false;
    while(items->Next(1,&item,NULL)==S_OK){
        ComPtr<INetConnection> connection;
        HRESULT hr=item.punkVal->QueryInterface(IID_PPV_ARGS(&connection));
        VariantClear(&item);
        CHECK(hr);
        ComPtr<INetConnectionProps> props;
        ComPtr<INetSharingConfiguration> config;
        CHECK(manager->get_NetConnectionProps(connection.Get(),&props));
        CHECK(manager->get_INetSharingConfigurationForINetConnection(connection.Get(),&config));
        BSTR guid;
        CHECK(props->get_Guid(&guid));
        GUID id;
        hr=CLSIDFromString(guid,&id);
        SysFreeString(guid);
        CHECK(hr);
        if(id==tap){
            target=config;
            connection->Rename(name);
        }
        if(id==uplink)source=config;
        VARIANT_BOOL enabled;
        CHECK(config->get_SharingEnabled(&enabled));
        if(!enabled)continue;
        SHARINGCONNECTIONTYPE type;
        CHECK(config->get_SharingConnectionType(&type));
        if(type==ICSSHARINGTYPE_PUBLIC)old=config;
        else if(id==tap)shared=true;
        else return false;
    }
    if(!source||!target||(old&&!shared))return false;
    if(old==source&&shared){
        SC_HANDLE scm=OpenSCManagerW(NULL,NULL,SC_MANAGER_CONNECT);
        if(!scm)return false;
        SC_HANDLE service=OpenServiceW(scm,L"SharedAccess",SERVICE_START);
        CloseServiceHandle(scm);
        if(!service)return false;
        bool started=StartServiceW(service,0,NULL)||GetLastError()==ERROR_SERVICE_ALREADY_RUNNING;
        CloseServiceHandle(service);
        return started;
    }
    if(shared){CHECK(target->DisableSharing());}
    if(old&&FAILED(old->DisableSharing())){
        target->EnableSharing(ICSSHARINGTYPE_PRIVATE);
        return false;
    }
    if(SUCCEEDED(source->EnableSharing(ICSSHARINGTYPE_PUBLIC))){
        if(SUCCEEDED(target->EnableSharing(ICSSHARINGTYPE_PRIVATE)))return true;
        source->DisableSharing();
    }
    if(old)old->EnableSharing(ICSSHARINGTYPE_PUBLIC);
    if(shared)target->EnableSharing(ICSSHARINGTYPE_PRIVATE);
    return false;
}

extern "C" __declspec(dllexport) BOOL StartSharing(PCWSTR inf)
{
    GUID tap;
    if(!Adapter(tap,inf))return FALSE;
    SOCKADDR_INET dest={},best;
    dest.si_family=AF_INET;
    dest.Ipv4.sin_addr.S_un.S_addr=0x01010101;
    MIB_IPFORWARD_ROW2 route;
    MIB_IF_ROW2 row={};
    if(GetBestRoute2(NULL,0,NULL,&dest,0,&route,&best))return FALSE;
    row.InterfaceLuid=route.InterfaceLuid;
    if(GetIfEntry2(&row)||!row.InterfaceAndOperStatusFlags.HardwareInterface)return FALSE;
    HRESULT hr=CoInitializeEx(NULL,COINIT_MULTITHREADED);
    if(FAILED(hr)&&hr!=RPC_E_CHANGED_MODE)return FALSE;
    bool ok=Share(tap,row.InterfaceGuid);
    if(SUCCEEDED(hr))CoUninitialize();
    return ok;
}
