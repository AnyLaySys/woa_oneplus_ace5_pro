#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
#include <wdmguid.h>
#include <GenericUsbFnIoctl.h>
#include <urs\1.0\UrsCx.h>

#define USB2_SESSION_VALID ((1u<<20)|(1u<<28))
#define USB2_PHY_OFFSET (0xc200-0xc110)
#define USB2_PHY_SUSPEND ((1u<<6)|(1u<<8))
#define CONTROL_SIZE (USB2_PHY_OFFSET+sizeof(ULONG))

typedef struct {
    PULONG Control,Vbus;
    PVOID Arrival;
    ULONG SavedPhy;
} CONTROLLER;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CONTROLLER,Controller)
#define TRY(call) do{NTSTATUS rc=(call);if(!NT_SUCCESS(rc))return rc;}while(0)

static NTSTATUS Resources(WDFDEVICE device,WDFIORESREQLIST requirements,URSIORESLIST host,URSIORESLIST function)
{
    UNREFERENCED_PARAMETER(device);
    if(!WdfIoResourceRequirementsListGetCount(requirements))return STATUS_DEVICE_CONFIGURATION_ERROR;
    WDFIORESLIST list=WdfIoResourceRequirementsListGetIoResList(requirements,0);
    for(ULONG i=0;i<WdfIoResourceListGetCount(list);i++){
        PIO_RESOURCE_DESCRIPTOR r=WdfIoResourceListGetDescriptor(list,i);
        if(r->Type==CmResourceTypeMemory&&r->u.Memory.MinimumAddress.QuadPart==0xa600000){
            TRY(UrsIoResourceListAppendDescriptor(host,r));
            return UrsIoResourceListAppendDescriptor(function,r);
        }
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

static NTSTATUS Switch(WDFDEVICE device,URS_ROLE role)
{
    CONTROLLER *c=Controller(device);
    ULONG v=READ_REGISTER_ULONG(c->Vbus)&~USB2_SESSION_VALID;
    if(role!=UrsRoleFunction)WRITE_REGISTER_ULONG(c->Vbus,v);
    PULONG phy=c->Control+USB2_PHY_OFFSET/sizeof(ULONG);
    if(role==UrsRoleFunction){
        ULONG value=READ_REGISTER_ULONG(phy);
        c->SavedPhy|=value&USB2_PHY_SUSPEND;
        WRITE_REGISTER_ULONG(phy,value&~USB2_PHY_SUSPEND);
    }else if(c->SavedPhy){
        WRITE_REGISTER_ULONG(phy,READ_REGISTER_ULONG(phy)|c->SavedPhy);
        c->SavedPhy=0;
    }
    if(role!=UrsRoleNone){
        ULONG g=READ_REGISTER_ULONG(c->Control);
        WRITE_REGISTER_ULONG(c->Control,(g&~0x3000u)|((ULONG)role<<12));
        if(role==UrsRoleFunction)WRITE_REGISTER_ULONG(c->Vbus,v|USB2_SESSION_VALID);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS Activate(PVOID notification,PVOID context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION n=notification;
    if(!IsEqualGUID(&n->Event,&GUID_DEVICE_INTERFACE_ARRIVAL))return STATUS_SUCCESS;
    WDFIOTARGET target;
    TRY(WdfIoTargetCreate((WDFDEVICE)context,NULL,&target));
    WDF_IO_TARGET_OPEN_PARAMS open;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open,n->SymbolicLinkName,GENERIC_READ|GENERIC_WRITE);
    open.ShareAccess=FILE_SHARE_READ|FILE_SHARE_WRITE;
    NTSTATUS status=WdfIoTargetOpen(target,&open);
    if(NT_SUCCESS(status)){
        WDF_REQUEST_SEND_OPTIONS options;
        WDF_REQUEST_SEND_OPTIONS_INIT(&options,WDF_REQUEST_SEND_OPTION_TIMEOUT);
        WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&options,WDF_REL_TIMEOUT_IN_SEC(3));
        status=WdfIoTargetSendIoctlSynchronously(target,NULL,IOCTL_GENERICUSBFN_ACTIVATE_USB_BUS,NULL,NULL,&options,NULL);
    }
    WdfObjectDelete(target);
    return status;
}

static NTSTATUS Prepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST translated)
{
    UNREFERENCED_PARAMETER(raw);
    CONTROLLER *c=Controller(device);
    for(ULONG i=0;i<WdfCmResourceListGetCount(translated);i++){
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(translated,i);
        if(r->Type!=CmResourceTypeMemory)continue;
        PHYSICAL_ADDRESS address=r->u.Memory.Start;
        if(address.QuadPart==0xa600000&&r->u.Memory.Length>=0xd93c){
            address.QuadPart+=0xc110;
            c->Control=MmMapIoSpaceEx(address,CONTROL_SIZE,PAGE_READWRITE|PAGE_NOCACHE);
        }else if(address.QuadPart==0xa6f8810&&r->u.Memory.Length==4)
            c->Vbus=MmMapIoSpaceEx(address,4,PAGE_READWRITE|PAGE_NOCACHE);
    }
    if(!c->Control||!c->Vbus)return STATUS_DEVICE_CONFIGURATION_ERROR;
    static const GUID function={0xfc8dadc9,0xf12a,0x427b,{0xa3,0x14,0x08,0x91,0x05,0xad,0x56,0x84}};
    UrsSetHardwareEventSupport(device,FALSE);
    return IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange,0,(PVOID)&function,
        WdfDriverWdmGetDriverObject(WdfDeviceGetDriver(device)),Activate,device,&c->Arrival);
}

static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST resources)
{
    UNREFERENCED_PARAMETER(resources);
    CONTROLLER *c=Controller(device);
    if(c->Arrival)IoUnregisterPlugPlayNotificationEx(c->Arrival);
    if(c->Control)MmUnmapIoSpace(c->Control,CONTROL_SIZE);
    if(c->Vbus)MmUnmapIoSpace(c->Vbus,4);
    RtlZeroMemory(c,sizeof(*c));
    return STATUS_SUCCESS;
}

static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(driver);
    TRY(UrsDeviceInitInitialize(init));
    WDF_PNPPOWER_EVENT_CALLBACKS events;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&events);
    events.EvtDevicePrepareHardware=Prepare;
    events.EvtDeviceReleaseHardware=Release;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&events);
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,CONTROLLER);
    WDFDEVICE device;
    TRY(WdfDeviceCreate(&init,&a,&device));
    URS_CONFIG config;
    URS_CONFIG_INIT(&config,UrsHostInterfaceTypeXhci,Resources);
    config.EvtUrsSetRole=Switch;
    return UrsDeviceInitialize(device,&config);
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config,Add);
    return WdfDriverCreate(driver,path,NULL,&config,NULL);
}
