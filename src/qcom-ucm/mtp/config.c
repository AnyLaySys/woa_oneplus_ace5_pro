#include "mtp.h"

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
    if(data)return ZwSetValueKey(key,&name,0,type,data,size);
    NTSTATUS st=ZwDeleteValueKey(key,&name);
    return st==STATUS_OBJECT_NAME_NOT_FOUND?STATUS_SUCCESS:st;
}

static NTSTATUS Copy(HANDLE key,PCWSTR from,PCWSTR to)
{
    UNICODE_STRING name;
    ULONG bytes,buffer[128];
    PKEY_VALUE_PARTIAL_INFORMATION info=(PVOID)buffer;
    RtlInitUnicodeString(&name,from);
    NTSTATUS st=ZwQueryValueKey(key,&name,KeyValuePartialInformation,info,sizeof(buffer),&bytes);
    return NT_SUCCESS(st)?Set(key,to,info->Type,info->Data,info->DataLength):st;
}

#define CHECK(call) if(!NT_SUCCESS(st=(call)))goto done

NTSTATUS Configure(BOOLEAN disk)
{
    HANDLE root=NULL,usb=NULL,cfg=NULL;
    NTSTATUS st;
    ULONG id=disk?0x8751:0x8750;
    WCHAR list[]=L"GenericUsbFn\0MTP\0";
    if(disk)list[RTL_NUMBER_OF(L"GenericUsbFn")]=0;
    UCHAR desc[]={9,4,0,0,2,8,6,80,0,7,5,1,2,0,2,0,7,5,129,2,0,2,0};
    CHECK(Open(&root,ROOT));
    CHECK(Open(&usb,ROOT L"\\Interfaces\\GenericUsbFn"));
    CHECK(Open(&cfg,ROOT L"\\Configurations\\Default"));
    if(disk){
        CHECK(Copy(usb,L"MSOSExtendedPropertyDescriptor",L"DefaultProperties"));
        CHECK(Copy(cfg,L"MSOSCompatIdDescriptor",L"DefaultCompat"));
        CHECK(Copy(usb,L"InterfaceDescriptor",L"DefaultDescriptor"));
        CHECK(Set(usb,L"InterfaceDescriptor",REG_BINARY,desc,sizeof(desc)));
        CHECK(Set(usb,L"MSOSExtendedPropertyDescriptor",0,NULL,0));
        CHECK(Set(cfg,L"MSOSCompatIdDescriptor",0,NULL,0));
    }else{
        st=Copy(usb,L"DefaultDescriptor",L"InterfaceDescriptor");
        if(st==STATUS_OBJECT_NAME_NOT_FOUND){st=STATUS_SUCCESS;goto done;}
        if(!NT_SUCCESS(st))goto done;
        CHECK(Copy(usb,L"DefaultProperties",L"MSOSExtendedPropertyDescriptor"));
        CHECK(Copy(cfg,L"DefaultCompat",L"MSOSCompatIdDescriptor"));
    }
    CHECK(Set(cfg,L"InterfaceList",REG_MULTI_SZ,list,disk?sizeof(L"GenericUsbFn\0"):sizeof(list)));
    CHECK(Set(root,L"idProduct",REG_DWORD,&id,sizeof(id)));
    if(!disk){
        CHECK(Set(usb,L"DefaultDescriptor",0,NULL,0));
        Set(usb,L"DefaultProperties",0,NULL,0);
        Set(cfg,L"DefaultCompat",0,NULL,0);
    }
done:
    if(cfg)ZwClose(cfg);
    if(usb)ZwClose(usb);
    if(root)ZwClose(root);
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

NTSTATUS PortMode(ULONG mode)
{
    HANDLE root=NULL,iad=NULL;
    NTSTATUS st;
    BOOLEAN net=mode==NCM;
    ULONG id=net?0x8753:mode?0x8752:0x8750,sub=net?13:2,protocol=!net;
    WCHAR data[]=L"Ncm\0Ethernet\0",serial[]=L"ACM\0Data\0";
    CHECK(Open(&root,ROOT));
    CHECK(Open(&iad,ROOT L"\\Associations\\IpOverUsb"));
    CHECK(Set(iad,L"InterfaceList",REG_MULTI_SZ,net?data:serial,net?sizeof(data):sizeof(serial)));
    CHECK(Set(iad,L"bFunctionSubClass",REG_DWORD,&sub,sizeof(sub)));
    CHECK(Set(iad,L"bFunctionProtocol",REG_DWORD,&protocol,sizeof(protocol)));
    CHECK(Set(root,L"CurrentConfiguration",REG_SZ,mode?L"Terminal":L"Default",mode?sizeof(L"Terminal"):sizeof(L"Default")));
    st=Set(root,L"idProduct",REG_DWORD,&id,sizeof(id));
done:
    if(iad)ZwClose(iad);
    if(root)ZwClose(root);
    return st;
}
