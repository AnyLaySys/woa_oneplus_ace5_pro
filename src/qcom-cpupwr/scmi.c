#include "cpupower.h"
typedef struct { ULONG Count,Words[120]; } SM_REPLY;

static ULONG Read(ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(Sm.Mailbox+offset));
}
static VOID Write(ULONG offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(Sm.Mailbox+offset),value);
}

#define CPUCP_RX_MAP    0x4000
#define CPUCP_RX_STATUS 0x4400
#define CPUCP_RX_CLEAR  0x4800
#define CPUCP_RX_ENABLE 0x4c00
#define SCMI_TIMEOUT    1000000ULL

static ULONG64 ReadRx(ULONG offset) {
    return READ_REGISTER_ULONG64((PULONG64)(Sm.ScmiRx+offset));
}
static VOID WriteRx(ULONG offset,ULONG64 value) {
    WRITE_REGISTER_ULONG64((PULONG64)(Sm.ScmiRx+offset),value);
}

static BOOLEAN ScmiIsr(PKINTERRUPT interrupt,PVOID context) {
    UNREFERENCED_PARAMETER(interrupt);
    UNREFERENCED_PARAMETER(context);
    if(!(ReadRx(CPUCP_RX_STATUS)&1))return FALSE;
    WriteRx(CPUCP_RX_CLEAR,1);
    KeInsertQueueDpc(&Sm.ScmiDpc,NULL,NULL);
    return TRUE;
}

static NTSTATUS WaitForReply(ULONG header,ULONG *status) {
    ULONG64 timestamp;
    ULONGLONG deadline=KeQueryInterruptTimePrecise(&timestamp)+SCMI_TIMEOUT;
    for(;;) {
        ULONGLONG now=KeQueryInterruptTimePrecise(&timestamp);
        if(now>=deadline)return STATUS_IO_TIMEOUT;
        LARGE_INTEGER timeout={.QuadPart=-(LONGLONG)(deadline-now)};
        if(KeWaitForSingleObject(&Sm.ScmiDone,Executive,KernelMode,FALSE,&timeout)!=STATUS_SUCCESS)
            return STATUS_IO_TIMEOUT;
        *status=Read(4);
        if((*status&3) && ((*status&2) || Read(24)==header))return STATUS_SUCCESS;
    }
}

static NTSTATUS SmScmiRequest(ULONG command,ULONG domain,ULONG index,SM_REPLY *reply) {
    ULONG bytes,header,status,i;
    LARGE_INTEGER begin,frequency,now,delay;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_PARAMETER;
    switch(command) {
    case 0:case 1:bytes=0;break;
    case 3:bytes=4;break;
    case 4:bytes=8;if(index>=SM_LEVEL_COUNT)return STATUS_INVALID_PARAMETER;break;
    case 7:bytes=8;
        if(index>=SM_LEVEL_COUNT)
            return STATUS_ACCESS_DENIED;
        break;
    default:return STATUS_ACCESS_DENIED;
    }
    status=Read(4);
    if(!(status&1) || (status&2))return STATUS_DEVICE_BUSY;
    header=command | (0x13u<<10) | ((++Sm.Token&1023u)<<18);
    BOOLEAN interrupt=Sm.Interrupts[0]!=NULL;
    if(interrupt)KeClearEvent(&Sm.ScmiDone);
    Write(4,0);Write(16,interrupt?1:0);Write(20,4+bytes);Write(24,header);
    if(bytes>=4)Write(28,domain);
    if(bytes==8)Write(32,index);
    KeMemoryBarrier();WRITE_REGISTER_ULONG((PULONG)(Sm.Doorbell+0x104),header);
    if(interrupt) {
        NTSTATUS result=WaitForReply(header,&status);
        if(!NT_SUCCESS(result))return result;
    } else {
        begin=KeQueryPerformanceCounter(&frequency);
        delay.QuadPart=-1000;
        for(;;) {
            status=Read(4);if(status&3)break;
            now=KeQueryPerformanceCounter(NULL);
            if(now.QuadPart-begin.QuadPart>frequency.QuadPart/10)return STATUS_IO_TIMEOUT;
            if(now.QuadPart-begin.QuadPart<frequency.QuadPart/10000)KeStallExecutionProcessor(5);
            else KeDelayExecutionThread(KernelMode,FALSE,&delay);
        }
    }
    KeMemoryBarrier();bytes=Read(20);
    if((status&2) || Read(24)!=header || bytes<8 || bytes>488 || (bytes&3))
        return STATUS_DEVICE_PROTOCOL_ERROR;
    if((LONG)Read(28)!=0)return STATUS_UNSUCCESSFUL;
    if(reply) {
        reply->Count=(bytes-8)/4;
        for(i=0;i<reply->Count;i++)reply->Words[i]=Read(32+i*4);
    }
    return STATUS_SUCCESS;
}

NTSTATUS SmScmiSet(ULONG domain,ULONG index) {
    if(domain>=2)return STATUS_INVALID_PARAMETER;
    NTSTATUS status=SmScmiRequest(7,domain,index,NULL);
    InterlockedExchange(&Sm.Applied[domain],NT_SUCCESS(status)?(LONG)index:-1);
    return status;
}

NTSTATUS SmScmiInitialize(VOID) {
    PHYSICAL_ADDRESS address;SM_REPLY reply;ULONG domain,index;NTSTATUS status;
    KeInitializeEvent(&Sm.ScmiDone,SynchronizationEvent,FALSE);
    KeInitializeDpc(&Sm.ScmiDpc,SmSignalEvent,&Sm.ScmiDone);
    address.QuadPart=0x17b4e000;
    Sm.Mailbox=MmMapIoSpaceEx(address,4096,PAGE_READWRITE|PAGE_NOCACHE);
    address.QuadPart=0x17830000;
    Sm.Doorbell=MmMapIoSpaceEx(address,4096,PAGE_READWRITE|PAGE_NOCACHE);
    if(!Sm.Mailbox || !Sm.Doorbell)return STATUS_INSUFFICIENT_RESOURCES;
    status=SmScmiRequest(0,0,0,&reply);
    if(!NT_SUCCESS(status) || !reply.Count || reply.Words[0]!=0x40000)return STATUS_NOT_SUPPORTED;
    status=SmScmiRequest(1,0,0,&reply);
    if(!NT_SUCCESS(status) || !reply.Count || (reply.Words[0]&65535)!=2)return STATUS_NOT_SUPPORTED;
    for(domain=0;domain<2;domain++) {
        status=SmScmiRequest(3,domain,0,&reply);
        if(!NT_SUCCESS(status) || reply.Count<4 || (reply.Words[0]&0x42000000)!=0x42000000)
            return STATUS_NOT_SUPPORTED;
        Sm.NominalKhz[domain]=reply.Words[2];
        if(Sm.NominalKhz[domain]<SmFrequencyKhz[domain][0] ||
           Sm.NominalKhz[domain]>SmFrequencyKhz[domain][SM_LEVEL_COUNT-1])return STATUS_NOT_SUPPORTED;
        for(index=0;index<SM_LEVEL_COUNT;index++) {
            status=SmScmiRequest(4,domain,index,&reply);
            if(!NT_SUCCESS(status) || reply.Count<6 || ! (reply.Words[0]&0xfff) ||
               reply.Words[4]!=SmFrequencyKhz[domain][index] || reply.Words[5]!=index)
                return STATUS_NOT_SUPPORTED;
        }
        Sm.Applied[domain]=-1;
        status=SmScmiSet(domain,0);if(!NT_SUCCESS(status))return status;
    }
    return STATUS_SUCCESS;
}
NTSTATUS SmScmiConnect(PHYSICAL_ADDRESS address,PCM_PARTIAL_RESOURCE_DESCRIPTOR resource) {
    Sm.ScmiRx=MmMapIoSpaceEx(address,0x5000,PAGE_READWRITE|PAGE_NOCACHE);
    if(!Sm.ScmiRx)return STATUS_INSUFFICIENT_RESOURCES;
    Sm.ScmiRxMap=ReadRx(CPUCP_RX_MAP)&1;
    Sm.ScmiRxEnable=ReadRx(CPUCP_RX_ENABLE)&1;
    WriteRx(CPUCP_RX_ENABLE,ReadRx(CPUCP_RX_ENABLE)&~1ULL);
    WriteRx(CPUCP_RX_CLEAR,1);
    NTSTATUS status=SmConnectInterrupt(resource,ScmiIsr,NULL,&Sm.Interrupts[0]);
    if(NT_SUCCESS(status)) {
        WriteRx(CPUCP_RX_MAP,ReadRx(CPUCP_RX_MAP)|1);
        WriteRx(CPUCP_RX_ENABLE,ReadRx(CPUCP_RX_ENABLE)|1);
        SM_REPLY reply;
        status=SmScmiRequest(0,0,0,&reply);
        if(NT_SUCCESS(status) && (!reply.Count || reply.Words[0]!=0x40000))
            status=STATUS_DEVICE_PROTOCOL_ERROR;
    }
    if(!NT_SUCCESS(status))SmScmiDisconnect();
    return status;
}

VOID SmScmiDisconnect(VOID) {
    if(!Sm.ScmiRx)return;
    WriteRx(CPUCP_RX_ENABLE,ReadRx(CPUCP_RX_ENABLE)&~1ULL);
    if(Sm.Interrupts[0]) {
        SmDisconnectInterrupt(Sm.Interrupts[0]);
        Sm.Interrupts[0]=NULL;
        KeRemoveQueueDpc(&Sm.ScmiDpc);
        KeFlushQueuedDpcs();
    }
    WriteRx(CPUCP_RX_CLEAR,1);
    WriteRx(CPUCP_RX_MAP,(ReadRx(CPUCP_RX_MAP)&~1ULL)|Sm.ScmiRxMap);
    WriteRx(CPUCP_RX_ENABLE,(ReadRx(CPUCP_RX_ENABLE)&~1ULL)|Sm.ScmiRxEnable);
    MmUnmapIoSpace(Sm.ScmiRx,0x5000);
    Sm.ScmiRx=NULL;
}

VOID SmScmiClose(VOID) {
    if(Sm.Mailbox)MmUnmapIoSpace(Sm.Mailbox,4096);
    if(Sm.Doorbell)MmUnmapIoSpace(Sm.Doorbell,4096);
    Sm.Mailbox=Sm.Doorbell=NULL;
}
