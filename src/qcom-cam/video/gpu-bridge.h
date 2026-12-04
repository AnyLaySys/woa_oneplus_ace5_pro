#pragma once
#include <wdmsec.h>
static struct {
    PDEVICE_OBJECT Device;
    PDRIVER_DISPATCH Dispatch[IRP_MJ_MAXIMUM_FUNCTION+1];
    PDRIVER_UNLOAD Unload;
    KMUTEX Lock;
    KEVENT Work,Done;
    PEPROCESS Process;
    BOOLEAN Ready,Active,Claimed,Abandoned;
    ULONG NextId;
    HANDLE Parent,SessionParent,SessionKey;
    BOOLEAN Closing;
    QCAM_GPU_JOB Job;
    PUCHAR Output;
    NTSTATUS Status;
    PMDL Mdl[4];
    PVOID Mapping[4];
    ULONGLONG Address[4];
} Gpu;

static VOID GpuUnmap(VOID) {
    KAPC_STATE state;BOOLEAN attached=Gpu.Process&&PsGetCurrentProcess()!=Gpu.Process;
    if(attached)KeStackAttachProcess(Gpu.Process,&state);
    for(ULONG i=0;i<4;i++) {
        if(Gpu.Mapping[i]){MmUnmapLockedPages(Gpu.Mapping[i],Gpu.Mdl[i]);Gpu.Mapping[i]=NULL;}
        if(Gpu.Mdl[i]){IoFreeMdl(Gpu.Mdl[i]);Gpu.Mdl[i]=NULL;}
        Gpu.Address[i]=0;
    }
    if(attached)KeUnstackDetachProcess(&state);
}

static NTSTATUS GpuParentIo(HANDLE parent,ULONG code) {
    IO_STATUS_BLOCK io={0};NTSTATUS status=ZwDeviceIoControlFile(parent,NULL,NULL,NULL,&io,code,NULL,0,NULL,0);
    if(status==STATUS_PENDING){status=ZwWaitForSingleObject(parent,FALSE,NULL);if(NT_SUCCESS(status))status=io.Status;}
    return status;
}

static VOID GpuEndMappings(VOID) {
    GpuUnmap();
    if(Gpu.SessionParent){NTSTATUS status=GpuParentIo(Gpu.SessionParent,QCAM_GPU_UNPIN);if(!NT_SUCCESS(status)){Gpu.Status=status;return;}ZwClose(Gpu.SessionParent);Gpu.SessionParent=NULL;}
    Gpu.SessionKey=NULL;Gpu.Closing=FALSE;
}

static VOID GpuEndSession(HANDLE parent) {
    KeWaitForSingleObject(&Gpu.Lock,Executive,KernelMode,FALSE,NULL);
    if(Gpu.SessionKey==parent){Gpu.Closing=TRUE;if(!Gpu.Active)GpuEndMappings();}
    KeReleaseMutex(&Gpu.Lock,FALSE);
}

static BOOLEAN GpuAvailable(VOID) {
    KeWaitForSingleObject(&Gpu.Lock,Executive,KernelMode,FALSE,NULL);
    BOOLEAN ready=Gpu.Ready&&!Gpu.Active;KeReleaseMutex(&Gpu.Lock,FALSE);return ready;
}

static VOID GpuReleaseAbandoned(VOID) {
    if(!Gpu.Abandoned||!Gpu.Parent)return;
    QCAM_GPU_FEEDBACK feedback={sizeof(feedback),QCAM_ABI,0,0,0,Gpu.Job.Frame.Time.Sequence,0};IO_STATUS_BLOCK io={0};
    NTSTATUS status=ZwDeviceIoControlFile(Gpu.Parent,NULL,NULL,NULL,&io,QCAM_GPU_RELEASE,&feedback,sizeof(feedback),NULL,0);
    if(status==STATUS_PENDING)ZwWaitForSingleObject(Gpu.Parent,FALSE,NULL);
    ZwClose(Gpu.Parent);Gpu.Parent=NULL;Gpu.Abandoned=FALSE;
}

static NTSTATUS GpuRender(HANDLE parent,const QCAM_GPU_RAW *raw,ULONG width,ULONG height,BOOLEAN yuy2,PUCHAR output,BOOLEAN *retained) {
    if(*retained)return STATUS_DEVICE_BUSY;
    KeWaitForSingleObject(&Gpu.Lock,Executive,KernelMode,FALSE,NULL);
    if(!Gpu.Ready||Gpu.Active){KeReleaseMutex(&Gpu.Lock,FALSE);return STATUS_DEVICE_NOT_READY;}
    if(Gpu.SessionParent&&(Gpu.SessionKey!=parent||Gpu.Closing)){KeReleaseMutex(&Gpu.Lock,FALSE);return STATUS_DEVICE_BUSY;}
    if(!Gpu.SessionParent) {
        NTSTATUS pinned=ZwDuplicateObject(ZwCurrentProcess(),parent,ZwCurrentProcess(),&Gpu.SessionParent,0,OBJ_KERNEL_HANDLE,DUPLICATE_SAME_ACCESS);
        if(NT_SUCCESS(pinned))pinned=GpuParentIo(Gpu.SessionParent,QCAM_GPU_PIN);
        if(!NT_SUCCESS(pinned)){if(Gpu.SessionParent){ZwClose(Gpu.SessionParent);Gpu.SessionParent=NULL;}KeReleaseMutex(&Gpu.Lock,FALSE);return pinned;}
        Gpu.SessionKey=parent;
    }
    NTSTATUS duplicated=ZwDuplicateObject(ZwCurrentProcess(),parent,ZwCurrentProcess(),&Gpu.Parent,0,OBJ_KERNEL_HANDLE,DUPLICATE_SAME_ACCESS);
    if(!NT_SUCCESS(duplicated)){KeReleaseMutex(&Gpu.Lock,FALSE);return duplicated;}
    RtlZeroMemory(&Gpu.Job,sizeof(Gpu.Job));Gpu.Job.Size=sizeof(Gpu.Job);Gpu.Job.Abi=QCAM_ABI;
    Gpu.Job.Id=++Gpu.NextId;Gpu.Job.Width=width;Gpu.Job.Height=height;Gpu.Job.Yuy2=yuy2;
    Gpu.Job.Bytes=width*height*(yuy2?2u:3u)/ (yuy2?1u:2u);Gpu.Job.Frame=*raw;
    Gpu.Output=output;Gpu.Status=STATUS_PENDING;Gpu.Active=TRUE;Gpu.Claimed=Gpu.Abandoned=FALSE;
    KeClearEvent(&Gpu.Done);KeSetEvent(&Gpu.Work,IO_NO_INCREMENT,FALSE);KeReleaseMutex(&Gpu.Lock,FALSE);
    LARGE_INTEGER timeout;timeout.QuadPart=-50000000;
    NTSTATUS waited=KeWaitForSingleObject(&Gpu.Done,Executive,KernelMode,FALSE,&timeout);
    KeWaitForSingleObject(&Gpu.Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=Gpu.Status;
    if(waited==STATUS_TIMEOUT&&Gpu.Active) {
        if(Gpu.Claimed){Gpu.Abandoned=TRUE;*retained=TRUE;}
        else {Gpu.Active=FALSE;KeClearEvent(&Gpu.Work);}
        Gpu.Output=NULL;status=STATUS_IO_TIMEOUT;
    } else {Gpu.Output=NULL;Gpu.Active=FALSE;}
    if(!*retained&&Gpu.Parent){ZwClose(Gpu.Parent);Gpu.Parent=NULL;}
    KeReleaseMutex(&Gpu.Lock,FALSE);return status;
}

static NTSTATUS GpuDispatch(PDEVICE_OBJECT device,PIRP irp) {
    PIO_STACK_LOCATION stack=IoGetCurrentIrpStackLocation(irp);
    if(device!=Gpu.Device)return Gpu.Dispatch[stack->MajorFunction](device,irp);
    NTSTATUS status=STATUS_INVALID_DEVICE_REQUEST;ULONG_PTR bytes=0;
    if(stack->MajorFunction==IRP_MJ_DEVICE_CONTROL&&stack->Parameters.DeviceIoControl.IoControlCode==QCAM_GPU_WAIT) {
        LARGE_INTEGER timeout;timeout.QuadPart=-5000000;
        KeWaitForSingleObject(&Gpu.Work,Executive,KernelMode,FALSE,&timeout);
    }
    KeWaitForSingleObject(&Gpu.Lock,Executive,KernelMode,FALSE,NULL);
    if(stack->MajorFunction==IRP_MJ_CREATE) {
        if(Gpu.Process)status=STATUS_DEVICE_BUSY;
        else {Gpu.Process=IoGetRequestorProcess(irp);ObReferenceObject(Gpu.Process);status=STATUS_SUCCESS;}
    } else if(stack->MajorFunction==IRP_MJ_CLEANUP) {
        Gpu.Ready=FALSE;GpuEndMappings();GpuReleaseAbandoned();Gpu.Status=STATUS_CANCELLED;Gpu.Active=FALSE;Gpu.Output=NULL;
        KeSetEvent(&Gpu.Done,IO_NO_INCREMENT,FALSE);KeSetEvent(&Gpu.Work,IO_NO_INCREMENT,FALSE);
        if(Gpu.Process){ObDereferenceObject(Gpu.Process);Gpu.Process=NULL;}status=STATUS_SUCCESS;
    } else if(stack->MajorFunction==IRP_MJ_CLOSE)status=STATUS_SUCCESS;
    else if(stack->MajorFunction==IRP_MJ_DEVICE_CONTROL&&Gpu.Process==IoGetRequestorProcess(irp)) {
        ULONG code=stack->Parameters.DeviceIoControl.IoControlCode;
        ULONG input=stack->Parameters.DeviceIoControl.InputBufferLength,output=stack->Parameters.DeviceIoControl.OutputBufferLength;
        if(code==QCAM_GPU_READY) {
            if(!input&&!output){Gpu.Ready=TRUE;status=STATUS_SUCCESS;}
        } else if(code==QCAM_GPU_WAIT) {
            if(input||output!=sizeof(QCAM_GPU_JOB))status=STATUS_INVALID_PARAMETER;
            else if(!Gpu.Ready||!Gpu.Active||Gpu.Claimed)status=STATUS_NO_MORE_ENTRIES;
            else {
                status=STATUS_SUCCESS;
                ULONG indexes[2]={4,4};
                KAPC_STATE state;BOOLEAN attached=PsGetCurrentProcess()!=Gpu.Process;
                if(attached)KeStackAttachProcess(Gpu.Process,&state);
                __try {
                    for(ULONG i=0;i<2;i++) {
                        ULONG index=4;
                        for(ULONG j=0;j<4;j++)if(Gpu.Address[j]==Gpu.Job.Frame.Raw[i]&&Gpu.Mapping[j]){index=j;break;}
                        if(index==4) {
                            for(ULONG j=0;j<4;j++)if(!Gpu.Mdl[j]){index=j;break;}
                            if(index==4){status=STATUS_INSUFFICIENT_RESOURCES;break;}
                            Gpu.Mdl[index]=IoAllocateMdl((PVOID)(ULONG_PTR)Gpu.Job.Frame.Raw[i],Gpu.Job.Frame.Bytes,FALSE,FALSE,NULL);
                            if(!Gpu.Mdl[index]){status=STATUS_INSUFFICIENT_RESOURCES;break;}
                            MmBuildMdlForNonPagedPool(Gpu.Mdl[index]);
                            Gpu.Mapping[index]=MmMapLockedPagesSpecifyCache(Gpu.Mdl[index],UserMode,MmCached,NULL,FALSE,NormalPagePriority|MdlMappingNoWrite|MdlMappingNoExecute);
                            if(!Gpu.Mapping[index]){status=STATUS_INSUFFICIENT_RESOURCES;break;}
                            Gpu.Address[index]=Gpu.Job.Frame.Raw[i];
                        }
                        indexes[i]=index;
                    }
                } __except(EXCEPTION_EXECUTE_HANDLER){status=GetExceptionCode();}
                if(attached)KeUnstackDetachProcess(&state);
                if(NT_SUCCESS(status)) {
                    QCAM_GPU_JOB job=Gpu.Job;for(ULONG i=0;i<2;i++)job.Frame.Raw[i]=(ULONGLONG)(ULONG_PTR)Gpu.Mapping[indexes[i]];
                    RtlCopyMemory(irp->AssociatedIrp.SystemBuffer,&job,sizeof(job));bytes=sizeof(job);Gpu.Claimed=TRUE;KeClearEvent(&Gpu.Work);
                } else {GpuEndMappings();Gpu.Status=status;Gpu.Active=FALSE;KeSetEvent(&Gpu.Done,IO_NO_INCREMENT,FALSE);}
            }
        } else if(code==QCAM_GPU_COMPLETE) {
            QCAM_GPU_RESULT *result=irp->AssociatedIrp.SystemBuffer;
            if(input!=sizeof(*result)||!Gpu.Active||!Gpu.Claimed||result->Size!=sizeof(*result)||result->Abi!=QCAM_ABI||result->Id!=Gpu.Job.Id||
               result->Reserved[0]||result->Reserved[1]||result->Reserved[2]||result->Bytes!=Gpu.Job.Bytes||output!=result->Bytes)status=STATUS_INVALID_PARAMETER;
            else {
                status=(NTSTATUS)result->Status;
                if(NT_SUCCESS(status)&&!Gpu.Abandoned) {
                    PUCHAR source=irp->MdlAddress?MmGetSystemAddressForMdlSafe(irp->MdlAddress,NormalPagePriority|MdlMappingNoExecute):NULL;
                    if(!source)status=STATUS_INSUFFICIENT_RESOURCES;
                    else RtlCopyMemory(Gpu.Output,source,result->Bytes);
                }
                if(Gpu.Closing)GpuEndMappings();GpuReleaseAbandoned();Gpu.Status=status;Gpu.Active=FALSE;KeSetEvent(&Gpu.Done,IO_NO_INCREMENT,FALSE);status=STATUS_SUCCESS;
            }
        }
    }
    KeReleaseMutex(&Gpu.Lock,FALSE);irp->IoStatus.Status=status;irp->IoStatus.Information=bytes;IoCompleteRequest(irp,IO_NO_INCREMENT);return status;
}

static VOID GpuUnload(PDRIVER_OBJECT object) {
    UNICODE_STRING link=RTL_CONSTANT_STRING(L"\\DosDevices\\qcom-cam-gpu");IoDeleteSymbolicLink(&link);
    if(Gpu.Device){IoDeleteDevice(Gpu.Device);Gpu.Device=NULL;}if(Gpu.Unload)Gpu.Unload(object);
}

static NTSTATUS GpuInitialize(PDRIVER_OBJECT object) {
    static const GUID guid={0xb83c06a1,0x87de,0x44a2,{0xb6,0xc8,0x17,0x43,0xc1,0xb7,0xd1,0x50}};
    UNICODE_STRING name=RTL_CONSTANT_STRING(L"\\Device\\QcomCamGpu"),link=RTL_CONSTANT_STRING(L"\\DosDevices\\qcom-cam-gpu");
    UNICODE_STRING security=RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    KeInitializeMutex(&Gpu.Lock,0);KeInitializeEvent(&Gpu.Work,NotificationEvent,FALSE);KeInitializeEvent(&Gpu.Done,NotificationEvent,FALSE);
    NTSTATUS status=IoCreateDeviceSecure(object,0,&name,FILE_DEVICE_UNKNOWN,FILE_DEVICE_SECURE_OPEN,TRUE,&security,&guid,&Gpu.Device);
    if(!NT_SUCCESS(status))return status;
    status=IoCreateSymbolicLink(&link,&name);if(!NT_SUCCESS(status)){IoDeleteDevice(Gpu.Device);Gpu.Device=NULL;return status;}
    for(ULONG i=0;i<=IRP_MJ_MAXIMUM_FUNCTION;i++)if(object->MajorFunction[i]){Gpu.Dispatch[i]=object->MajorFunction[i];object->MajorFunction[i]=GpuDispatch;}
    Gpu.Unload=object->DriverUnload;object->DriverUnload=GpuUnload;Gpu.Device->Flags&=~DO_DEVICE_INITIALIZING;return STATUS_SUCCESS;
}
