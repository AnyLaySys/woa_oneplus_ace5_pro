#include <ntifs.h>
#include "sia9177.h"
#include "usb-phy.inc"
#include "vooc-irq.inc"
static const ULONG PinFirst[]={2,72,101,121,164};
static const ULONG PinSizes[]={0x1000,0x2000,0x1000,0x4000,0x1000};
PUCHAR SiaPin(PSIA_DEVICE Dev,ULONG pin){for(ULONG i=0;i<RTL_NUMBER_OF(PinFirst);i++)if(pin>=PinFirst[i]&&pin<PinFirst[i]+PinSizes[i]/0x1000)return Dev->Pins[i]+(pin-PinFirst[i])*0x1000;return NULL;}

VOID
SiaSleep (
    _In_ ULONG Milliseconds
    )
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread (KernelMode, FALSE, &Interval);
}

NTSTATUS
SiaAmpsProbe (PSIA_DEVICE Dev)
{
    static const UCHAR Addresses[] = { 0x6C, 0x6D };
    static const ULONG Pins[] = { 2, 164 };
    ULONG Index;
    USHORT Value;
    NTSTATUS Status = SiaI2cInit (Dev);
    if (!NT_SUCCESS (Status)) return Status;
    for (Index = 0; Index < 2; Index++) {
        SiaGpioOutput (Dev, Pins[Index], TRUE);
        SiaSleep (6);
        SiaGpioOutput (Dev, Pins[Index], FALSE);
        SiaSleep (6);
        Status = SiaRegRead (Dev, Addresses[Index], 6, &Value);
        if (!NT_SUCCESS (Status)) return Status;
        if ((Value & 0xFFF0u) != 0x5890u) return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

static VOID SiaRpcPollTimer(PEX_TIMER Timer, PVOID Context)
{
    UNREFERENCED_PARAMETER(Timer);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
}

static VOID
SiaWorker (PVOID Context)
{
    PSIA_DEVICE Dev = Context;
    BOOLEAN LinkReady = FALSE, TimerHeld = FALSE;
    BOOLEAN VoocPriority=FALSE;KPRIORITY Priority=0;
    NTSTATUS Status;
    LARGE_INTEGER Wait;
    PEX_TIMER RpcTimer = ExAllocateTimer(SiaRpcPollTimer, &Dev->WorkEvent, EX_TIMER_HIGH_RESOLUTION);
    for (;;) {
        BOOLEAN Vooc=Dev->Link && Dev->Link->Charge.Running && Dev->Link->Charge.Normal==2;
        if(Vooc && !VoocPriority){Priority=KeSetPriorityThread(KeGetCurrentThread(),LOW_REALTIME_PRIORITY+1);VoocPriority=TRUE;}
        if(!Vooc && VoocPriority){KeSetPriorityThread(KeGetCurrentThread(),Priority);VoocPriority=FALSE;}
        BOOLEAN RpcFast = Dev->Link && QcomRpcFast();
        BOOLEAN Fast=Dev->Link && (QCH_FAST_POLL(&Dev->Link->Charge) || RpcFast);
        if(Fast && !TimerHeld){ExSetTimerResolution(10000,TRUE);TimerHeld=TRUE;}
        if(!Fast && TimerHeld){ExSetTimerResolution(0,FALSE);TimerHeld=FALSE;}
        Wait.QuadPart = Fast?-10000LL:-200000LL;
        if (RpcFast && RpcTimer) ExSetTimer(RpcTimer, -5000LL, 0, NULL);
        KeWaitForSingleObject (&Dev->WorkEvent, Executive, KernelMode, FALSE,
            RpcFast && RpcTimer ? NULL : &Wait);
        if (RpcFast && RpcTimer) ExCancelTimer(RpcTimer, NULL);
        if (Dev->Stopping) break;
        if(!TimerHeld)ExSetTimerResolution (10000, TRUE);
        Status = STATUS_SUCCESS;
        if (!LinkReady) {
            Status = SiaLinkStart (Dev);
            LinkReady = NT_SUCCESS (Status);
            if (!LinkReady) SiaLinkStop (Dev);
        }
        if (NT_SUCCESS (Status)) {
            UsbClockPoll(Dev,Dev->Link&&Dev->Link->Usb.Otg.Phase>=OtgEnable&&Dev->Link->Usb.Otg.Phase<=OtgDisable);
            SiaLinkPoll (Dev);
            if (Dev->Running || ((Dev->VoiceRequested & SIA_VOICE_ACTIVE) && KeQueryInterruptTime()/10000 >= (ULONGLONG)Dev->VoiceRetryAt)) SiaAudioRun (Dev);
        }
        if (!NT_SUCCESS(Status)) {
            InterlockedExchange (&Dev->Running, 0);
            for (ULONG Index = 0; Index < 2; Index++) {
                Dev->Stream[Index].Status = Status;
                KeSetEvent (&Dev->Stream[Index].ReadyEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent (&Dev->Stream[Index].IdleEvent, IO_NO_INCREMENT, FALSE);
            }
        }
        if(!TimerHeld)ExSetTimerResolution (0, FALSE);
    }
    if (RpcTimer) ExDeleteTimer(RpcTimer, TRUE, TRUE, NULL);
    if(VoocPriority)KeSetPriorityThread(KeGetCurrentThread(),Priority);
    if(TimerHeld)ExSetTimerResolution(0,FALSE);
    SiaLinkStop (Dev);
    for (ULONG Index = 0; Index < 2; Index++) {
        KeSetEvent (&Dev->Stream[Index].ReadyEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent (&Dev->Stream[Index].IdleEvent, IO_NO_INCREMENT, FALSE);
    }
    PsTerminateSystemThread (STATUS_SUCCESS);
}

NTSTATUS
SiaHardwareStart (PSIA_DEVICE Dev,PDEVICE_OBJECT Device,PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource,PCM_PARTIAL_RESOURCE_DESCRIPTOR Irq)
{
    PHYSICAL_ADDRESS Physical;
    OBJECT_ATTRIBUTES Attributes;
    RtlZeroMemory (Dev, sizeof (*Dev));
    Dev->Pdo=IoGetDeviceAttachmentBaseRef(Device);
    Dev->Gain[0]=Dev->Gain[1]=SIA_GAIN_ONE;
    Dev->MicVolume=SIA_MIC_VOLUME_DEFAULT;
    KeInitializeEvent (&Dev->WorkEvent, SynchronizationEvent, TRUE);
    KeInitializeEvent (&Dev->VoiceDone, NotificationEvent, FALSE);
    KeInitializeEvent (&Dev->RecordDone, NotificationEvent, FALSE);
    KeInitializeSpinLock (&Dev->RecordLock);
    for (ULONG Index = 0; Index < 2; Index++) {
        KeInitializeEvent (&Dev->Stream[Index].IdleEvent, NotificationEvent, TRUE);
        KeInitializeEvent (&Dev->Stream[Index].ReadyEvent, NotificationEvent, FALSE);
        KeInitializeSpinLock (&Dev->Stream[Index].NotifyLock);
    }
    Dev->SeSize = Resource->u.Memory.Length;
    Dev->Se = MmMapIoSpaceEx (Resource->u.Memory.Start, Dev->SeSize, PAGE_READWRITE | PAGE_NOCACHE);
    Physical.QuadPart = SIA_GCC_PHYS;
    Dev->Gcc = MmMapIoSpaceEx (Physical, SIA_GCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    for(ULONG i=0;i<RTL_NUMBER_OF(PinFirst);i++) {
        Physical.QuadPart=SIA_TLMM_PHYS+PinFirst[i]*0x1000;
        Dev->Pins[i]=MmMapIoSpaceEx(Physical,PinSizes[i],PAGE_READWRITE|PAGE_NOCACHE);
        if(!Dev->Pins[i])return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!Dev->Se || !Dev->Gcc) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS Status=SiaVoocStart(Dev,Irq);
    if(!NT_SUCCESS(Status))return Status;
    InitializeObjectAttributes (&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread (&Dev->Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, SiaWorker, Dev);
    if (NT_SUCCESS(Status)) SiaVoiceBind(Dev);
    return Status;
}

VOID
SiaStreamStop (PSIA_DEVICE Dev, BOOLEAN Capture)
{
    PSIA_PCM Pcm = &Dev->Stream[Capture != FALSE];
    InterlockedAnd (&Dev->Running, ~(1L << (Capture != FALSE)));
    KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
    if (Dev->Thread) KeWaitForSingleObject (&Pcm->IdleEvent, Executive, KernelMode, FALSE, NULL);
    if (Pcm->PcmSize) Pcm->ReadOffset = (ULONG)((ULONGLONG)Pcm->PlayedBytes % Pcm->PcmSize);
}

NTSTATUS
SiaStreamStart (PSIA_DEVICE Dev, BOOLEAN Capture)
{
    PSIA_PCM Pcm = &Dev->Stream[Capture != FALSE];
    LONG Bit = 1L << (Capture != FALSE);
    if (Dev->Stopping || !Dev->Thread || !Pcm->Pcm || !Pcm->PcmSize || Dev->RetainedDma) return STATUS_DEVICE_NOT_READY;
    if (InterlockedCompareExchange (&Dev->Running, 0, 0) & Bit) return STATUS_SUCCESS;
    Pcm->Status = STATUS_PENDING;
    KeClearEvent (&Pcm->IdleEvent);
    KeClearEvent (&Pcm->ReadyEvent);
    InterlockedOr (&Dev->Running, Bit);
    KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
    if(Capture) {
        LARGE_INTEGER Timeout;Timeout.QuadPart=-100000000LL;
        NTSTATUS Status=KeWaitForSingleObject(&Pcm->ReadyEvent,Executive,KernelMode,FALSE,&Timeout);
        if(Status!=STATUS_SUCCESS){SiaStreamStop(Dev,Capture);return STATUS_IO_TIMEOUT;}
        return Pcm->Status;
    }
    return STATUS_SUCCESS;
}

VOID
SiaHardwareStop (PSIA_DEVICE Dev)
{
    PVOID ThreadObject;
    InterlockedExchange (&Dev->Stopping, 1);
    KeSetEvent(&Dev->VoiceDone, IO_NO_INCREMENT, FALSE);
    InterlockedExchange (&Dev->RecordRequested, 0);
    KeSetEvent(&Dev->RecordDone, IO_NO_INCREMENT, FALSE);
    SiaVoiceBind(NULL);
    InterlockedExchange (&Dev->Running, 0);
    if (Dev->Thread) {
        KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
        if (NT_SUCCESS (ObReferenceObjectByHandle (Dev->Thread, SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObject, NULL))) {
            KeWaitForSingleObject (ThreadObject, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject (ThreadObject);
        }
        ZwClose (Dev->Thread);
        Dev->Thread = NULL;
    }
    UsbClockStop(Dev);
    SiaVoocStop(Dev);
    if (Dev->Se) MmUnmapIoSpace (Dev->Se, Dev->SeSize);
    if (Dev->Gcc) MmUnmapIoSpace (Dev->Gcc, SIA_GCC_SIZE);
    for(ULONG i=0;i<RTL_NUMBER_OF(PinSizes);i++)if(Dev->Pins[i]){MmUnmapIoSpace(Dev->Pins[i],PinSizes[i]);Dev->Pins[i]=NULL;}
    Dev->Se = Dev->Gcc = NULL;
    if(Dev->Pdo){ObDereferenceObject(Dev->Pdo);Dev->Pdo=NULL;}
}
