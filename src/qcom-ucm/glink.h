#pragma once
enum { UsbDetached,UsbHost,UsbFunction,UsbPause,UsbResume };
static inline NTSTATUS UsbChannel(PCALLBACK_OBJECT *channel)
{
    UNICODE_STRING name=RTL_CONSTANT_STRING(L"\\Callback\\HummerUsbPort");
    OBJECT_ATTRIBUTES a;
    InitializeObjectAttributes(&a,&name,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE|OBJ_PERMANENT,NULL,NULL);
    return ExCreateCallback(channel,&a,TRUE,TRUE);
}
