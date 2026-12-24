#include <ntddk.h>
#include <wdf.h>
#define TRY(call) do{NTSTATUS rc=(call);if(!NT_SUCCESS(rc))return rc;}while(0)

static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init);

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config,Add);
    return WdfDriverCreate(driver,path,NULL,&config,NULL);
}
