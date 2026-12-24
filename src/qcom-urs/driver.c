#include "../qcom-ucm/usb_wdf.h"
#include "../qcom-ucm/glink.h"
#include <urs\1.0\UrsCx.h>

#define USB2_SESSION_VALID ((1u<<20)|(1u<<28))
#define USB2_PHY_OFFSET (0xc200-0xc110)
#define USB2_PHY_SUSPEND ((1u<<6)|(1u<<8))
#define CONTROL_SIZE (USB2_PHY_OFFSET+sizeof(ULONG))

typedef struct {
    PULONG Control,Vbus;
    ULONG SavedPhy;
    PVOID Registration;
} CONTROLLER;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CONTROLLER,Controller)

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

static VOID Disconnect(PVOID context,PVOID query,PVOID role)
{
    PULONG vbus=context;
    if(!query&&PtrToLong(role)!=UsbFunction&&PtrToLong(role)!=UsbResume)
        WRITE_REGISTER_ULONG(vbus,READ_REGISTER_ULONG(vbus)&~USB2_SESSION_VALID);
}

static void Unregister(CONTROLLER *c)
{
    if(c->Registration){
        ExUnregisterCallback(c->Registration);
        c->Registration=NULL;
    }
}

static NTSTATUS Switch(WDFDEVICE device,URS_ROLE role)
{
    CONTROLLER *c=Controller(device);
    Unregister(c);
    ULONG v=READ_REGISTER_ULONG(c->Vbus)&~USB2_SESSION_VALID;
    PULONG phy=c->Control+USB2_PHY_OFFSET/sizeof(ULONG);
    if(role==UrsRoleFunction){
        PCALLBACK_OBJECT channel;
        TRY(UsbChannel(&channel));
        c->Registration=ExRegisterCallback(channel,Disconnect,c->Vbus);
        ObDereferenceObject(channel);
        if(!c->Registration)return STATUS_INSUFFICIENT_RESOURCES;
        ULONG value=READ_REGISTER_ULONG(phy);
        c->SavedPhy|=value&USB2_PHY_SUSPEND;
        WRITE_REGISTER_ULONG(phy,value&~USB2_PHY_SUSPEND);
    }else{
        WRITE_REGISTER_ULONG(c->Vbus,v);
        if(c->SavedPhy){
            WRITE_REGISTER_ULONG(phy,READ_REGISTER_ULONG(phy)|c->SavedPhy);
            c->SavedPhy=0;
        }
    }
    if(role!=UrsRoleNone){
        ULONG g=READ_REGISTER_ULONG(c->Control);
        WRITE_REGISTER_ULONG(c->Control,(g&~0x3000u)|((ULONG)role<<12));
        if(role==UrsRoleFunction)WRITE_REGISTER_ULONG(c->Vbus,v|USB2_SESSION_VALID);
    }
    return STATUS_SUCCESS;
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
    UrsSetHardwareEventSupport(device,FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST resources)
{
    UNREFERENCED_PARAMETER(resources);
    CONTROLLER *c=Controller(device);
    Unregister(c);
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
