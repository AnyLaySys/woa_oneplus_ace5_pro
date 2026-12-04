#define RPC_CID 7u
#define RPC_SIZE 0x10000u
#define RPC_MAX 0x500000u
#include "../platform/lock.h"
typedef struct {
    ULONG Pid, Tid;
    ULONGLONG Context;
    ULONG Handle, Scalar;
    ULONGLONG Address, Size;
} RPC_MESSAGE;
typedef struct {
    ULONGLONG Pointer, Length;
} RPC_ARGUMENT;
typedef struct {
    ULONG Count, Index;
} RPC_BUFFER;
typedef struct {
    ULONGLONG Address, Size;
} RPC_PAGE;
typedef struct {
    volatile LONG State;
    KEVENT Event;
    PFILE_OBJECT File;
    PUCHAR Data;
    PHYSICAL_ADDRESS Physical;
    RPC_MESSAGE Message;
    ULONG Offset[16], Result, Pid, Pd, DataSize;
    BOOLEAN Sent, ReleaseSent, Detached;
    ULONGLONG Release;
} RPC_CALL;
static struct {
    KMUTEX Lock;
    KEVENT Ready;
    PSIA_LINK Link;
    PKEVENT Work;
    volatile LONG64 FastUntil;
    ULONG Rcid, Count, Iid[8], Size[8], LocalIid;
    BOOLEAN Opening, Acked, Requested, Free[8], Closing;
    ULONGLONG Sequence;
    RPC_CALL Call[4];
    PUCHAR AudioHeap;
    ULONGLONG AudioHeapPhys;
    BOOLEAN AudioHeapSent;
} Rpc;
VOID QcomRpcInit(VOID) {
    KeInitializeSpinLock(&SeeLock);
    KeInitializeMutex(&Rpc.Lock, 0);
    KeInitializeEvent(&Rpc.Ready, NotificationEvent, FALSE);
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
        KeInitializeEvent(&Rpc.Call[i].Event, NotificationEvent, FALSE);
}
BOOLEAN QcomRpcFast(VOID) {
    if (KeQueryInterruptTime() >= (ULONGLONG)InterlockedCompareExchange64(&Rpc.FastUntil, 0, 0)) return FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
        LONG state = InterlockedCompareExchange(&Rpc.Call[i].State, 0, 0);
        if (state == 1 || state == 2) return TRUE;
    }
    return FALSE;
}
static VOID RpcCancel(PDEVICE_OBJECT device, PIRP irp) {
    UNREFERENCED_PARAMETER(device);
    RPC_CALL *c = irp->Tail.Overlay.DriverContext[0];
    KeSetEvent(&c->Event, IO_NO_INCREMENT, FALSE);
    IoReleaseCancelSpinLock(irp->CancelIrql);
}
VOID QcomSmc(ULONGLONG *Registers);
NTSTATUS QcomRpcOpen(PFILE_OBJECT file) {
    file->FsContext2 = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KEVENT), 'fRpQ');
    if (!file->FsContext2) return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(file->FsContext2, NotificationEvent, FALSE);
    return STATUS_SUCCESS;
}
VOID QcomRpcClose(PFILE_OBJECT file) {
    if (file->FsContext2) ExFreePoolWithTag(file->FsContext2, 'fRpQ');
    file->FsContext2 = NULL;
}
NTSTATUS QcomRpcReady(PFILE_OBJECT file) {
    PVOID events[] = { file->FsContext2, &Rpc.Ready };
    NTSTATUS status = KeWaitForMultipleObjects(2, events, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
    return status == STATUS_WAIT_1 ? STATUS_SUCCESS : STATUS_CANCELLED;
}
static NTSTATUS RpcAudioHeap(VOID) {
    if (Rpc.AudioHeap) return Rpc.AudioHeapPhys ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
    PHYSICAL_ADDRESS Low = {0}, High, Boundary = {0}; High.QuadPart = 0xffffffffULL;
    PUCHAR Heap = MmAllocateContiguousMemorySpecifyCache(0x1000000, Low, High, Boundary, MmNonCached);
    PUCHAR Page = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmNonCached);
    if (!Heap || !Page) {
        if (Heap) MmFreeContiguousMemorySpecifyCache(Heap, 0x1000000, MmNonCached);
        if (Page) MmFreeContiguousMemorySpecifyCache(Page, PAGE_SIZE, MmNonCached);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Heap, 0x1000000);
    KeMemoryBarrier();
    ULONGLONG Address = (MmGetPhysicalAddress(Heap).QuadPart + 0x3fffff) & ~0x3fffffULL;
    ULONGLONG Physical = MmGetPhysicalAddress(Page).QuadPart;
    RtlZeroMemory(Page, PAGE_SIZE);
    *(ULONG *)(Page + 0) = 3;
    *(ULONGLONG *)(Page + 0x40) = Address;
    *(ULONGLONG *)(Page + 0x48) = 0xc00000;
    *(ULONG *)(Page + 0x80) = 0x16; *(ULONG *)(Page + 0x84) = 7;
    *(ULONG *)(Page + 0x98) = 0x25; *(ULONG *)(Page + 0x9c) = 7;
    ULONGLONG *Extra = (ULONGLONG *)(Page + 0x100);
    Extra[0] = 4; Extra[1] = Physical + 0x80; Extra[2] = 48;
    PLATFORM_LOCK_GUARD Guard = {0};
    NTSTATUS Status = PlatformLockAcquireNamed(&Guard, L"\\Device\\AnyLaySys.Scm.Serialization.v1", 30000);
    if (!NT_SUCCESS(Status)) {
        MmFreeContiguousMemorySpecifyCache(Page, PAGE_SIZE, MmNonCached);
        MmFreeContiguousMemorySpecifyCache(Heap, 0x1000000, MmNonCached);
        return Status;
    }
    ULONGLONG R[8] = {0};
    LONG Result = 0;
    __try {
        R[0] = 0x42000c16; R[1] = 0x1117; R[2] = Physical + 0x40;
        R[3] = 16; R[4] = Physical; R[5] = Physical + 0x100; R[6] = 0;
        for (ULONG I = 0; I < 500; I++) {
            ULONGLONG Resume[8]; RtlCopyMemory(Resume, R, sizeof(R));
            QcomSmc(R);
            Result = (LONG)R[0];
            if (Result == 1) { Resume[0] = 1; Resume[6] = R[6]; RtlCopyMemory(R, Resume, sizeof(R)); continue; }
            if (Result != 2) break;
            if (I + 1 == 500) break;
            ULONG Context = (ULONG)R[2];
            ULONGLONG Wake[8] = {0xc2002403}; QcomSmc(Wake);
            SiaSleep(2);
            RtlZeroMemory(R, sizeof(R)); R[0] = 0x42002402; R[1] = 1; R[2] = Context;
        }
    } __finally {
        PlatformLockRelease(&Guard);
    }
    if (Result == 1 || Result == 2) { Rpc.AudioHeap = Heap; return STATUS_IO_TIMEOUT; }
    MmFreeContiguousMemorySpecifyCache(Page, PAGE_SIZE, MmNonCached);
    if ((LONG)R[0] || R[1]) {
        MmFreeContiguousMemorySpecifyCache(Heap, 0x1000000, MmNonCached);
        return STATUS_DEVICE_NOT_READY;
    }
    Rpc.AudioHeap = Heap; Rpc.AudioHeapPhys = Address;
    return STATUS_SUCCESS;
}

NTSTATUS QcomRpcInvoke(PIRP irp, PULONG bytes) {
    PIO_STACK_LOCATION p = IoGetCurrentIrpStackLocation(irp);
    QCOM_RPC_PACKET *q = irp->AssociatedIrp.SystemBuffer;
    ULONG base = FIELD_OFFSET(QCOM_RPC_PACKET, Data);
    ULONG input = p->Parameters.DeviceIoControl.InputBufferLength,
          output = p->Parameters.DeviceIoControl.OutputBufferLength;
    if (input < base || output < base || !q || q->Count > 16 ||
        q->Count != ((q->Scalar >> 16) & 255) + ((q->Scalar >> 8) & 255) || (q->Scalar & 255))
        return STATUS_INVALID_PARAMETER;
    ULONG in = (q->Scalar >> 16) & 255, used = (40 * q->Count + 388 + 127) & ~127u;
    BOOLEAN ListenerNext = q->Handle == 7 && q->Scalar == 0x06020200 && q->Count == 4 &&
        q->Arg[0].Length == 16 && q->Arg[2].Length == 16;
    for (ULONG i = 0; i < q->Count; i++) {
        ULONG limit = i < in ? input : output;
        QCOM_RPC_ARGUMENT *a = &q->Arg[i];
        if (a->Offset < base || a->Offset > limit || a->Length > limit - a->Offset)
            return STATUS_INVALID_PARAMETER;
        used = (used + 127) & ~127u;
        if (used > RPC_MAX - PAGE_SIZE || a->Length > RPC_MAX - PAGE_SIZE - used) return STATUS_BUFFER_TOO_SMALL;
        used += a->Length;
    }
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    RPC_CALL *c = NULL;
    NTSTATUS status = STATUS_DEVICE_BUSY;
    if (KeReadStateEvent(p->FileObject->FsContext2)) {
        status = STATUS_CANCELLED;
        goto done;
    }
    if (!Rpc.Link || Rpc.Closing) {
        status = STATUS_DEVICE_NOT_CONNECTED;
        goto done;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
        if (Rpc.Call[i].Release && Rpc.Call[i].File == p->FileObject) goto done;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
        if ((!Rpc.Call[i].File || Rpc.Call[i].File == p->FileObject) &&
            !InterlockedCompareExchange(&Rpc.Call[i].State, -1, 0)) {
            c = &Rpc.Call[i];
            break;
        }
    if (!c) goto done;
    ULONG Need = max(RPC_SIZE, (used + 2 * PAGE_SIZE - 1) & ~(PAGE_SIZE - 1u));
    if (!c->Data || c->DataSize < Need) {
        status = SiaDspMemoryAcquire();
        if (!NT_SUCCESS(status)) goto reset;
        PHYSICAL_ADDRESS low = { 0 }, high, boundary = { 0 };
        high.QuadPart = 0xffffffffULL;
        PUCHAR Data = MmAllocateContiguousMemorySpecifyCache(Need, low, high, boundary, MmNonCached);
        if (!Data) { status = STATUS_INSUFFICIENT_RESOURCES; goto reset; }
        RtlZeroMemory(Data, Need);
        if (c->Data) MmFreeContiguousMemorySpecifyCache(c->Data, c->DataSize, MmNonCached);
        c->Data = Data; c->DataSize = Need;
        c->Physical = MmGetPhysicalAddress(c->Data);
    } else {
        RtlZeroMemory(c->Data, ListenerNext && c->File == p->FileObject ? used - q->Arg[3].Length : used);
    }
    RPC_ARGUMENT *args = (RPC_ARGUMENT *)c->Data;
    RPC_BUFFER *bufs = (RPC_BUFFER *)(args + q->Count);
    RPC_PAGE *pages = (RPC_PAGE *)(bufs + q->Count);
    ULONG at = (40 * q->Count + 388 + 127) & ~127u;
    for (ULONG i = 0; i < q->Count; i++) {
        at = (at + 127) & ~127u;
        c->Offset[i] = at;
        args[i].Pointer = (ULONGLONG)(ULONG_PTR)(c->Data + at);
        args[i].Length = q->Arg[i].Length;
        bufs[i].Count = q->Arg[i].Length ? 1 : 0;
        bufs[i].Index = i;
        pages[i].Address = ((ULONGLONG)c->Physical.QuadPart + (at & ~(PAGE_SIZE - 1u))) | 0x100000000ULL;
        pages[i].Size = (q->Arg[i].Length + (at & (PAGE_SIZE - 1u)) + PAGE_SIZE - 1u) & ~(PAGE_SIZE - 1u);
        if (i < in) RtlCopyMemory(c->Data + at, (PUCHAR)q + q->Arg[i].Offset, q->Arg[i].Length);
        at += q->Arg[i].Length;
    }
    ULONG Pid = IoGetRequestorProcessId(irp), Pd = 2;
    BOOLEAN AudioInit = q->Handle == 1 && q->Scalar == 0x08030000 && q->Count == 3;
    if (q->Handle == 1 && in && q->Arg[0].Length >= sizeof(ULONG)) {
        Pid = *(ULONG *)(c->Data + c->Offset[0]); Pd = AudioInit ? 1 : 2;
    } else {
        for (ULONG I = 0; I < RTL_NUMBER_OF(Rpc.Call); I++)
            if (Rpc.Call[I].File == p->FileObject && Rpc.Call[I].Pid) { Pid = Rpc.Call[I].Pid; Pd = Rpc.Call[I].Pd; break; }
    }
    if (AudioInit) {
        if (q->Arg[0].Length != 12 || q->Arg[1].Length != 8 || q->Arg[2].Length != 16 ||
            RtlCompareMemory(c->Data + c->Offset[1], "audiopd", 8) != 8) { status = STATUS_INVALID_PARAMETER; goto reset; }
        status = RpcAudioHeap();
        if (!NT_SUCCESS(status)) goto reset;
        *(ULONG *)(c->Data + c->Offset[0] + 8) = Rpc.AudioHeapSent ? 0 : 1;
        ULONGLONG *Heap = (ULONGLONG *)(c->Data + c->Offset[2]);
        Heap[0] = Rpc.AudioHeapSent ? 0 : Rpc.AudioHeapPhys;
        Heap[1] = Rpc.AudioHeapSent ? 0 : 0xc00000;
    }
    c->Message = (RPC_MESSAGE){ q->Handle == 1 ? 0 : Pid, HandleToUlong(PsGetCurrentThreadId()),
        (++Rpc.Sequence << 16) | ((ULONGLONG)(c - Rpc.Call + 1) << 8) | Pd, q->Handle, q->Scalar,
        (ULONGLONG)c->Physical.QuadPart | 0x100000000ULL, (used + PAGE_SIZE - 1u) & ~(PAGE_SIZE - 1u) };
    if (!c->File) ObReferenceObject(p->FileObject);
    c->File = p->FileObject; c->Pid = Pid; c->Pd = Pd;
    c->Result = 0;
    c->Sent = FALSE;
    c->Detached = FALSE;
    KeClearEvent(&c->Event);
    irp->Tail.Overlay.DriverContext[0] = c;
    KIRQL level;
    IoAcquireCancelSpinLock(&level);
    if (irp->Cancel) {
        IoReleaseCancelSpinLock(level);
        status = STATUS_CANCELLED;
        goto reset;
    }
    IoSetCancelRoutine(irp, RpcCancel);
    InterlockedExchange(&c->State, 1);
    IoReleaseCancelSpinLock(level);
    InterlockedExchange64(&Rpc.FastUntil, (LONG64)(KeQueryInterruptTime() + 1000000));
    if (Rpc.Work) KeSetEvent(Rpc.Work, IO_NO_INCREMENT, FALSE);
    KeReleaseMutex(&Rpc.Lock, FALSE);
    KeWaitForSingleObject(&c->Event, Executive, KernelMode, FALSE, NULL);
    IoAcquireCancelSpinLock(&level);
    IoSetCancelRoutine(irp, NULL);
    IoReleaseCancelSpinLock(level);
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    status = Rpc.Closing || !Rpc.Link ? STATUS_DEVICE_NOT_CONNECTED
             : irp->Cancel || c->Detached ? STATUS_CANCELLED
                                      : STATUS_SUCCESS;
    if (NT_SUCCESS(status) && InterlockedCompareExchange(&c->State, 0, 0) == 3) {
        q->Result = c->Result;
        if (AudioInit && !c->Result) Rpc.AudioHeapSent = TRUE;
        *bytes = base;
        for (ULONG i = in; i < q->Count; i++) {
            ULONG length = q->Arg[i].Length;
            if (ListenerNext && i == 3) {
                ULONG actual = 0;
                if (!c->Result) RtlCopyMemory(&actual, c->Data + c->Offset[2] + 12, sizeof(actual));
                length = actual <= length ? actual : 0;
            }
            if (length) {
                RtlCopyMemory((PUCHAR)q + q->Arg[i].Offset, c->Data + c->Offset[i], length);
                *bytes = max(*bytes, q->Arg[i].Offset + length);
            }
        }
        InterlockedExchange(&c->State, 0);
    } else {
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_NOT_READY;
        if (InterlockedCompareExchange(&c->State, 0, 1) != 1 &&
            InterlockedCompareExchange(&c->State, 0, 3) != 3)
            InterlockedCompareExchange(&c->State, 4, 2);
    }
    goto done;
reset:
    InterlockedExchange(&c->State, 0);
done:
    KeReleaseMutex(&Rpc.Lock, FALSE);
    return status;
}
static VOID RpcRelease(RPC_CALL *c) {
    if (!c->Data || !c->Pid || c->Release) return;
    PUCHAR data = c->Data + c->DataSize - PAGE_SIZE;
    RtlZeroMemory(data, 516);
    RPC_ARGUMENT *a = (RPC_ARGUMENT *)data;
    RPC_BUFFER *b = (RPC_BUFFER *)(a + 1);
    RPC_PAGE *p = (RPC_PAGE *)(b + 1);
    a->Pointer = (ULONGLONG)(ULONG_PTR)(data + 512);
    a->Length = 4;
    b->Count = 1;
    p->Address = ((ULONGLONG)c->Physical.QuadPart + c->DataSize - PAGE_SIZE) | 0x100000000ULL;
    p->Size = PAGE_SIZE;
    RtlCopyMemory(data + 512, &c->Pid, 4);
    c->ReleaseSent = FALSE;
    KeMemoryBarrier();
    c->Release = (++Rpc.Sequence << 16) | ((ULONGLONG)(c - Rpc.Call + 5) << 8) | c->Pd;
}
VOID QcomRpcDetach(PFILE_OBJECT file) {
    if (!file->FsContext2) return;
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    KeSetEvent(file->FsContext2, IO_NO_INCREMENT, FALSE);
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
        if (Rpc.Call[i].File == file) {
            Rpc.Call[i].Detached = TRUE;
            RpcRelease(&Rpc.Call[i]);
            KeSetEvent(&Rpc.Call[i].Event, IO_NO_INCREMENT, FALSE);
        }
    KeReleaseMutex(&Rpc.Lock, FALSE);
}
static BOOLEAN RpcSend(PSIA_LINK l, const RPC_MESSAGE *message) {
    if (!Rpc.Acked || !Rpc.Rcid) return FALSE;
    ULONG i;
    for (i = 0; i < Rpc.Count && !(Rpc.Free[i] && Rpc.Size[i] >= sizeof(*message)); i++);
    if (i == Rpc.Count) {
        if (!Rpc.Requested)
            Rpc.Requested = SiaGlinkCmd(l, GLINK_CMD_RX_INTENT_REQ, RPC_CID, sizeof(*message));
        return FALSE;
    }
    UCHAR packet[16 + sizeof(*message)];
    ULONG h[] = { GLINK_CMD_TX_DATA | (RPC_CID << 16), Rpc.Iid[i], sizeof(*message), 0 };
    RtlCopyMemory(packet, h, sizeof(h));
    RtlCopyMemory(packet + 16, message, sizeof(*message));
    if (!SiaGlinkSend(l, packet, sizeof(packet))) return FALSE;
    Rpc.Free[i] = FALSE;
    return TRUE;
}
static VOID RpcPollLocked(PSIA_LINK l) {
    if (Rpc.Link != l || !l->VersionReady) return;
    BOOLEAN pending = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
        pending |= InterlockedCompareExchange(&Rpc.Call[i].State, 0, 0) == 1;
    if (!Rpc.Opening && !Rpc.Closing && pending) {
        static const CHAR name[] = "fastrpcglink-apps-dsp";
        UCHAR open[32] = { 0 };
        ULONG h[] = { GLINK_CMD_OPEN | (RPC_CID << 16), sizeof(name) };
        RtlCopyMemory(open, h, 8);
        RtlCopyMemory(open + 8, name, sizeof(name));
        Rpc.Opening = SiaGlinkSend(l, open, sizeof(open));
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
        RPC_CALL *c = &Rpc.Call[i];
        if (!c->Release || c->ReleaseSent) continue;
        RPC_MESSAGE m = { 0, 0, c->Release, 1, 0x01010000,
            ((ULONGLONG)c->Physical.QuadPart + c->DataSize - PAGE_SIZE) | 0x100000000ULL, PAGE_SIZE };
        c->ReleaseSent = RpcSend(l, &m);
    }
    if (Rpc.Closing) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
        RPC_CALL *c = &Rpc.Call[i];
        if (c->Detached) continue;
        if (InterlockedCompareExchange(&c->State, 2, 1) != 1) continue;
        c->Sent = TRUE;
        KeMemoryBarrier();
        if (!RpcSend(l, &c->Message)) {
            c->Sent = FALSE;
            if (InterlockedCompareExchange(&c->State, 1, 2) != 2) InterlockedCompareExchange(&c->State, 0, 4);
        }
    }
}
static VOID RpcPoll(PSIA_LINK l) {
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    RpcPollLocked(l);
    KeReleaseMutex(&Rpc.Lock, FALSE);
}
static BOOLEAN RpcHandleLocked(PSIA_LINK l, USHORT cmd, USHORT p1, ULONG p2, ULONG tail, const ULONG *frame) {
    if (cmd == GLINK_CMD_OPEN) {
        CHAR name[32] = { 0 };
        SiaFifoRead(l, tail + 8, (PUCHAR)name, min(p2 & 0xffff, 31u));
        if (strcmp(name, "fastrpcglink-apps-dsp")) return FALSE;
        Rpc.Rcid = p1;
        Rpc.LocalIid = 1;
        SiaGlinkCmd(l, GLINK_CMD_OPEN_ACK, p1, 0);
        ULONG intent[] = { GLINK_CMD_INTENT | (RPC_CID << 16), 1, 64, Rpc.LocalIid };
        SiaGlinkSend(l, (PUCHAR)intent, sizeof(intent));
        return TRUE;
    }
    if (cmd == GLINK_CMD_OPEN_ACK && p1 == RPC_CID) {
        Rpc.Acked = TRUE;
        return TRUE;
    }
    if (cmd == GLINK_CMD_CLOSE_ACK && p1 == RPC_CID) {
        Rpc.Acked = FALSE;
        return TRUE;
    }
    if (!Rpc.Rcid || p1 != Rpc.Rcid) return FALSE;
    if (cmd == GLINK_CMD_INTENT) {
        Rpc.Requested = FALSE;
        for (ULONG i = 0; i < p2; i++) {
            ULONG pair[2];
            SiaFifoRead(l, tail + 8 + i * 8, (PUCHAR)pair, 8);
            ULONG j;
            for (j = 0; j < Rpc.Count && Rpc.Iid[j] != pair[1]; j++);
            if (j < 8) {
                Rpc.Iid[j] = pair[1];
                Rpc.Size[j] = pair[0];
                Rpc.Free[j] = TRUE;
                Rpc.Count = max(Rpc.Count, j + 1);
            }
        }
        return TRUE;
    }
    if (cmd == GLINK_CMD_INTENT_REQ_ACK) {
        if (!p2) Rpc.Requested = FALSE;
        return TRUE;
    }
    if (cmd == GLINK_CMD_RX_DONE || cmd == GLINK_CMD_RX_DONE_REUSE) {
        for (ULONG i = 0; i < Rpc.Count; i++)
            if (Rpc.Iid[i] == p2) {
                if (cmd == GLINK_CMD_RX_DONE_REUSE) Rpc.Free[i] = TRUE;
                else {
                    --Rpc.Count;
                    Rpc.Iid[i] = Rpc.Iid[Rpc.Count];
                    Rpc.Size[i] = Rpc.Size[Rpc.Count];
                    Rpc.Free[i] = Rpc.Free[Rpc.Count];
                }
                break;
            }
        return TRUE;
    }
    if (cmd == GLINK_CMD_RX_INTENT_REQ) {
        ULONG intent[] = { GLINK_CMD_INTENT | (RPC_CID << 16), 1, 64, Rpc.LocalIid + 1 };
        BOOLEAN granted =
            p2 <= 64 && Rpc.LocalIid < MAXULONG && SiaGlinkSend(l, (PUCHAR)intent, sizeof(intent));
        if (granted) Rpc.LocalIid++;
        SiaGlinkCmd(l, GLINK_CMD_INTENT_REQ_ACK, RPC_CID, granted);
        return TRUE;
    }
    if (cmd == GLINK_CMD_TX_DATA || cmd == GLINK_CMD_TX_DATA_CONT) {
        if (cmd == GLINK_CMD_TX_DATA && !frame[1] && frame[0] >= 12 && frame[0] <= 64) {
            UCHAR response[64];
            SiaFifoRead(l, tail + 16, response, frame[0]);
            ULONGLONG context;
            ULONG result;
            RtlCopyMemory(&context, response, 8);
            RtlCopyMemory(&result, response + 8, 4);
            for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
                RPC_CALL *c = &Rpc.Call[i];
                if (c->Release && (c->Release >> 8) == (context >> 8)) {
                    c->Release = 0;
                    if (c->File) ObDereferenceObject(c->File);
                    c->File = NULL;
                    continue;
                }
                if ((c->Message.Context >> 8) != (context >> 8) || !c->Sent) continue;
                c->Result = result;
                c->Sent = FALSE;
                InterlockedExchange64(&Rpc.FastUntil, (LONG64)(KeQueryInterruptTime() + 1000000));
                KeMemoryBarrier();
                if (InterlockedCompareExchange(&c->State, 3, 2) == 2)
                    KeSetEvent(&c->Event, IO_NO_INCREMENT, FALSE);
                else InterlockedCompareExchange(&c->State, 0, 4);
            }
        }
        return TRUE;
    }
    if (cmd == GLINK_CMD_CLOSE) {
        SiaGlinkCmd(l, GLINK_CMD_CLOSE_ACK, p1, 0);
        Rpc.Rcid = 0;
        Rpc.Acked = FALSE;
        Rpc.Closing = TRUE;
        for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
            KeSetEvent(&Rpc.Call[i].Event, IO_NO_INCREMENT, FALSE);
        return TRUE;
    }
    return FALSE;
}
static BOOLEAN RpcHandle(PSIA_LINK l, USHORT cmd, USHORT p1, ULONG p2, ULONG tail, const ULONG *frame) {
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN handled = RpcHandleLocked(l, cmd, p1, p2, tail, frame);
    KeReleaseMutex(&Rpc.Lock, FALSE);
    return handled;
}
static VOID RpcStart(PSIA_DEVICE d) {
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    Rpc.Link = d->Link;
    Rpc.Work = &d->WorkEvent;
    Rpc.FastUntil = 0;
    Rpc.Closing = FALSE;
    Rpc.Opening = FALSE;
    Rpc.Acked = FALSE;
    Rpc.Rcid = Rpc.Count = 0;
    Rpc.Requested = FALSE;
    KeSetEvent(&Rpc.Ready, IO_NO_INCREMENT, FALSE);
    KeReleaseMutex(&Rpc.Lock, FALSE);
}
static VOID RpcStop(PSIA_DEVICE d) {
    PSIA_LINK l = d->Link;
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    Rpc.Closing = TRUE;
    KeClearEvent(&Rpc.Ready);
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
        RPC_CALL *c = &Rpc.Call[i];
        KeSetEvent(&c->Event, IO_NO_INCREMENT, FALSE);
        if (!c->Data || !c->Pid) continue;
        RpcRelease(c);
    }
    KeReleaseMutex(&Rpc.Lock, FALSE);
    for (ULONG tick = 0; tick < 1000; tick++) {
        BOOLEAN busy = FALSE;
        KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
        for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++)
            busy |= Rpc.Call[i].Sent || Rpc.Call[i].Release != 0;
        KeReleaseMutex(&Rpc.Lock, FALSE);
        if (!busy) break;
        RpcPoll(l);
        SiaLinkPoll(d);
        SiaSleep(1);
    }
    if (Rpc.Acked) SiaGlinkCmd(l, GLINK_CMD_CLOSE, RPC_CID, 0);
    KeWaitForSingleObject(&Rpc.Lock, Executive, KernelMode, FALSE, NULL);
    Rpc.Link = NULL;
    Rpc.Work = NULL;
    for (ULONG i = 0; i < RTL_NUMBER_OF(Rpc.Call); i++) {
        RPC_CALL *c = &Rpc.Call[i];
        if (!c->Data) continue;
        if (!c->Sent && !c->Release && !c->State) {
            if (c->File) ObDereferenceObject(c->File);
            c->File = NULL;
            MmFreeContiguousMemorySpecifyCache(c->Data, c->DataSize, MmNonCached);
            c->Data = NULL;
        } else if (c->Sent || c->Release) d->RetainedDma = TRUE;
    }
    KeReleaseMutex(&Rpc.Lock, FALSE);
}
