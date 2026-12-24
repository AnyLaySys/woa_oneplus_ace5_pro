#include "mtp.h"
#include <bcrypt.h>

#define ROOT L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\USBFN"

static NTSTATUS Open(HANDLE *key,PCWSTR path)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&name,path);
    InitializeObjectAttributes(&oa,&name,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    return ZwOpenKey(key,KEY_QUERY_VALUE|KEY_SET_VALUE,&oa);
}

static NTSTATUS Set(HANDLE key,PCWSTR field,ULONG type,PVOID data,ULONG size)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name,field);
    return ZwSetValueKey(key,&name,0,type,data,size);
}

WCHAR Manufacturer[64],Model[64],Product[128],DeviceSerial[33],Mac[13];

static NTSTATUS HardwareId(UCHAR *hash)
{
    ULONG length;
    NTSTATUS st=ExGetSystemFirmwareTable('RSMB',0,NULL,0,&length);
    if(st!=STATUS_BUFFER_TOO_SMALL)return st;
    PUCHAR table=ExAllocatePool2(POOL_FLAG_PAGED,length,MTP_TAG);
    if(!table)return STATUS_INSUFFICIENT_RESOURCES;
    st=ExGetSystemFirmwareTable('RSMB',0,table,length,NULL);
    if(NT_SUCCESS(st)){
        st=STATUS_NOT_FOUND;
        PUCHAR end=table+length;
        for(PUCHAR p=table+8;p+4<=end&&p[1]>=4&&p+p[1]<=end;){
            if(*p==1&&p[1]>=24){
                st=BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,p+8,16,hash,32);
                break;
            }
            p+=p[1];
            while(p+1<end&&(*p||p[1]))p++;
            p+=2;
        }
    }
    ExFreePool(table);
    return st;
}

NTSTATUS Identity(void)
{
    UCHAR hash[32];
    NTSTATUS st=HardwareId(hash);
    if(!NT_SUCCESS(st))return st;
    for(ULONG i=0;i<16;i++)RtlStringCchPrintfW(DeviceSerial+2*i,3,L"%02X",hash[i]);
    hash[16]=(hash[16]&0xfc)|2;
    for(ULONG i=0;i<6;i++)RtlStringCchPrintfW(Mac+2*i,3,L"%02X",hash[16+i]);
    UNICODE_STRING vendor,type;
    RtlInitEmptyUnicodeString(&vendor,Manufacturer,sizeof(Manufacturer));
    RtlInitEmptyUnicodeString(&type,Model,sizeof(Model));
    RTL_QUERY_REGISTRY_TABLE fields[]={
        {NULL,RTL_QUERY_REGISTRY_DIRECT|RTL_QUERY_REGISTRY_REQUIRED|RTL_QUERY_REGISTRY_TYPECHECK,L"SystemManufacturer",&vendor,REG_SZ<<RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {NULL,RTL_QUERY_REGISTRY_DIRECT|RTL_QUERY_REGISTRY_REQUIRED|RTL_QUERY_REGISTRY_TYPECHECK,L"SystemProductName",&type,REG_SZ<<RTL_QUERY_REGISTRY_TYPECHECK_SHIFT},
        {0}
    };
    st=RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE,L"\\Registry\\Machine\\Hardware\\Description\\System\\BIOS",fields,NULL,NULL);
    if(!NT_SUCCESS(st))return st;
    RtlStringCchPrintfW(Product,RTL_NUMBER_OF(Product),L"%wZ %wZ",&vendor,&type);
    HANDLE key;
    st=Open(&key,ROOT);
    if(!NT_SUCCESS(st))return st;
    st=Set(key,L"ManufacturerString",REG_SZ,Manufacturer,vendor.Length+sizeof(WCHAR));
    if(NT_SUCCESS(st))st=Set(key,L"ProductString",REG_SZ,Product,(ULONG)(wcslen(Product)+1)*sizeof(WCHAR));
    if(NT_SUCCESS(st))st=Set(key,L"SerialNumberString",REG_SZ,DeviceSerial,sizeof(DeviceSerial));
    ZwClose(key);
    return st;
}

NTSTATUS ConfigurePorts(ULONG storage,ULONG serial,ULONG net)
{
    HANDLE root,cfg;
    NTSTATUS st=Open(&root,ROOT);
    if(!NT_SUCCESS(st))return st;
    st=Open(&cfg,ROOT L"\\Configurations\\Default");
    if(NT_SUCCESS(st)){
        if(storage>=IMAGE)storage=2;
        serial=serial!=0;
        net=net!=0;
        ULONG id=0x8770+4*storage+serial+2*net;
        UCHAR number=(UCHAR)(4+2*(net+serial));
        WCHAR list[80]=L"GenericUsbFn\0Camera\0Audio\0Controls";
        PWSTR end=list+RTL_NUMBER_OF(L"GenericUsbFn\0Camera\0Audio\0Controls");
        PCWSTR extra[]={net?L"UsbNet":NULL,serial?(net?L"UsbConsole":L"UsbSerial"):NULL,storage==2?L"Drive":storage?L"MTP":NULL};
        if(storage){
            HANDLE key;
            st=Open(&key,storage==2?ROOT L"\\Interfaces\\Drive":ROOT L"\\Interfaces\\MTP");
            if(NT_SUCCESS(st)){
                UCHAR desc[]={9,4,number,0,3,6,1,1,9,7,5,5,2,0,2,0,7,5,133,2,0,2,0,7,5,134,3,28,0,6};
                if(storage==2)RtlCopyMemory(desc+4,"\x02\x08\x06\x50",4);
                st=Set(key,L"InterfaceDescriptor",REG_BINARY,desc,storage==2?23:sizeof(desc));
                ZwClose(key);
            }
        }
        for(ULONG i=0;i<RTL_NUMBER_OF(extra);i++)if(extra[i]){
            SIZE_T n=wcslen(extra[i])+1;
            RtlCopyMemory(end,extra[i],n*sizeof(WCHAR));
            end+=n;
        }
        if(NT_SUCCESS(st))st=Set(cfg,L"InterfaceList",REG_MULTI_SZ,list,(ULONG)((end-list+1)*sizeof(WCHAR)));
        if(NT_SUCCESS(st))st=Set(root,L"idProduct",REG_DWORD,&id,sizeof(id));
        ZwClose(cfg);
    }
    ZwClose(root);
    return st;
}

NTSTATUS OpenTap(HANDLE *handle,PFILE_OBJECT *file)
{
    HANDLE key;
    NTSTATUS st=Open(&key,ROOT);
    if(!NT_SUCCESS(st))return st;
    ULONG bytes,buffer[64];
    PKEY_VALUE_PARTIAL_INFORMATION value=(PVOID)buffer;
    UNICODE_STRING name=RTL_CONSTANT_STRING(L"Tap");
    st=ZwQueryValueKey(key,&name,KeyValuePartialInformation,value,sizeof(buffer),&bytes);
    ZwClose(key);
    if(!NT_SUCCESS(st))return st;
    if(value->Type!=REG_SZ||value->DataLength<sizeof(WCHAR))return STATUS_INVALID_PARAMETER;
    name.Buffer=(PWSTR)value->Data;
    name.MaximumLength=(USHORT)value->DataLength;
    name.Length=name.MaximumLength-sizeof(WCHAR);
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    InitializeObjectAttributes(&oa,&name,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    st=ZwOpenFile(handle,GENERIC_READ|GENERIC_WRITE|SYNCHRONIZE,&oa,&io,0,FILE_SYNCHRONOUS_IO_NONALERT);
    if(!NT_SUCCESS(st))return st;
    return ObReferenceObjectByHandle(*handle,0,*IoFileObjectType,KernelMode,(PVOID *)file,NULL);
}
