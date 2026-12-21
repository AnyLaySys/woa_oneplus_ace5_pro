#include <ntddk.h>
#include <wdf.h>
#include <ucm\1.0\UcmCx.h>
#include "glink.h"

typedef struct {
    UCMCONNECTOR Connector;
    WDFWORKITEM Work;
    PVOID Registration;
    volatile LONG Role;
    LONG Active;
} PORT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PORT,Port)
#define TRY(call) do{NTSTATUS rc=(call);if(!NT_SUCCESS(rc))return rc;}while(0)

static VOID Report(WDFWORKITEM work)
{
    PORT *p=Port((WDFDEVICE)WdfWorkItemGetParentObject(work));
    LONG role=p->Role;
    if(role==p->Active)return;
    if(p->Active){
        if(!NT_SUCCESS(UcmConnectorTypeCDetach(p->Connector)))return;
        p->Active=UsbDetached;
    }
    if(role){
        UCM_CONNECTOR_TYPEC_ATTACH_PARAMS params;
        UCM_CONNECTOR_TYPEC_ATTACH_PARAMS_INIT(&params,role==UsbHost?UcmTypeCPartnerUfp:UcmTypeCPartnerDfp);
        params.CurrentAdvertisement=UcmTypeCCurrentDefaultUsb;
        params.ChargingState=role==UsbHost?UcmChargingStateNotCharging:UcmChargingStateNominalCharging;
        if(NT_SUCCESS(UcmConnectorTypeCAttach(p->Connector,&params)))p->Active=role;
    }
}

static VOID Changed(PVOID context,PVOID query,PVOID role)
{
    PORT *p=context;
    if(!query){
        InterlockedExchange(&p->Role,PtrToLong(role));
        WdfWorkItemEnqueue(p->Work);
    }
}

static NTSTATUS Enter(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous)
{
    UNREFERENCED_PARAMETER(previous);
    PORT *p=Port(device);
    PCALLBACK_OBJECT channel;
    TRY(UsbChannel(&channel));
    p->Registration=ExRegisterCallback(channel,Changed,p);
    if(p->Registration){
        ExNotifyCallback(channel,(PVOID)&p->Role,NULL);
        WdfWorkItemEnqueue(p->Work);
    }
    ObDereferenceObject(channel);
    return p->Registration?STATUS_SUCCESS:STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS ExitD0(WDFDEVICE device,WDF_POWER_DEVICE_STATE next)
{
    UNREFERENCED_PARAMETER(next);
    PORT *p=Port(device);
    ExUnregisterCallback(p->Registration);
    WdfWorkItemFlush(p->Work);
    POWER_ACTION action=WdfDeviceGetSystemPowerAction(device);
    if(action!=PowerActionShutdown&&action!=PowerActionShutdownReset&&action!=PowerActionShutdownOff&&p->Active)
        UcmConnectorTypeCDetach(p->Connector);
    p->Active=UsbDetached;
    return STATUS_SUCCESS;
}

static NTSTATUS SetDataRole(UCMCONNECTOR connector,UCM_DATA_ROLE role)
{
    UNREFERENCED_PARAMETER(connector);
    UNREFERENCED_PARAMETER(role);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(driver);
    WDF_PNPPOWER_EVENT_CALLBACKS events;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&events);
    events.EvtDeviceD0Entry=Enter;
    events.EvtDeviceD0Exit=ExitD0;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&events);
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,PORT);
    WDFDEVICE device;
    TRY(WdfDeviceCreate(&init,&a,&device));
    PORT *p=Port(device);
    UCM_MANAGER_CONFIG manager;
    UCM_MANAGER_CONFIG_INIT(&manager);
    TRY(UcmInitializeDevice(device,&manager));
    UCM_CONNECTOR_TYPEC_CONFIG type;
    UCM_CONNECTOR_TYPEC_CONFIG_INIT(&type,UcmTypeCOperatingModeDrp,UcmTypeCCurrentDefaultUsb);
    type.EvtSetDataRole=SetDataRole;
    UCM_CONNECTOR_CONFIG config;
    UCM_CONNECTOR_CONFIG_INIT(&config,0);
    config.TypeCConfig=&type;
    TRY(UcmConnectorCreate(device,&config,NULL,&p->Connector));
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject=device;
    WDF_WORKITEM_CONFIG work;
    WDF_WORKITEM_CONFIG_INIT(&work,Report);
    return WdfWorkItemCreate(&work,&a,&p->Work);
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config,Add);
    return WdfDriverCreate(driver,path,NULL,&config,NULL);
}
