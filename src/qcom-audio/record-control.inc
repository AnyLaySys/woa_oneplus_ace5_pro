/* The file handle owns recording; closing it stops capture even after an app crash. */
NTSTATUS SiaRecordDiagnostics(PIRP Irp, PULONG Bytes) {
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.InputBufferLength) return STATUS_INVALID_PARAMETER;
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SIA_RECORD_DIAGNOSTICS)) return STATUS_BUFFER_TOO_SMALL;
    KeWaitForSingleObject(&VoiceLock, Executive, KernelMode, FALSE, NULL);
    PSIA_DEVICE Dev = VoiceDevice;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;
    if (Dev && !Dev->Stopping) {
        KIRQL Irql; KeAcquireSpinLock(&Dev->RecordLock, &Irql);
        SIA_RECORD_DIAGNOSTICS State = Dev->RecordDiagnostics;
        KeReleaseSpinLock(&Dev->RecordLock, Irql);
        State.Version = 1;
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &State, sizeof(State));
        *Bytes = sizeof(State); Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&VoiceLock, FALSE);
    return Status;
}

VOID SiaRecordDetach(PFILE_OBJECT File) {
    KeWaitForSingleObject(&VoiceLock, Executive, KernelMode, FALSE, NULL);
    PSIA_DEVICE Dev = VoiceDevice;
    if (Dev && Dev->RecordOwner == File) {
        Dev->RecordOwner = NULL;
        InterlockedExchange(&Dev->RecordRequested, 0);
        KeSetEvent(&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseMutex(&VoiceLock, FALSE);
}

NTSTATUS SiaRecordControl(PIRP Irp, PULONG Bytes) {
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Input = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG Output = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    BOOLEAN Read = Stack->Parameters.DeviceIoControl.IoControlCode == SIA_RECORD_READ_IOCTL;
    if ((Read && Input) || (!Read && Input && Input != sizeof(ULONG))) return STATUS_INVALID_PARAMETER;
    if (Output < sizeof(SIA_RECORD_STATE)) return STATUS_BUFFER_TOO_SMALL;
    ULONG Request = Input ? *(ULONG *)Irp->AssociatedIrp.SystemBuffer : 0;
    if (Request > 1) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&VoiceLock, Executive, KernelMode, FALSE, NULL);
    PSIA_DEVICE Dev = VoiceDevice;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;
    if (!Dev || Dev->Stopping) goto done;
    if ((Read || Input) && Dev->RecordOwner && Dev->RecordOwner != Stack->FileObject) {
        Status = STATUS_SHARING_VIOLATION; goto done;
    }
    if (Input) {
        BOOLEAN Wait = Request || Dev->RecordRequested || Dev->RecordActive;
        if (Request && !(Dev->VoiceApplied & SIA_VOICE_ACTIVE)) { Status = STATUS_DEVICE_NOT_READY; goto done; }
        if (Request && (Dev->RecordRequested || Dev->RecordActive)) { Status = STATUS_DEVICE_BUSY; goto done; }
        if (Request) {
            KIRQL Irql; KeAcquireSpinLock(&Dev->RecordLock, &Irql);
            Dev->RecordHead = Dev->RecordTail = Dev->RecordCount = 0;
            RtlZeroMemory(&Dev->RecordDiagnostics, sizeof(Dev->RecordDiagnostics));
            KeReleaseSpinLock(&Dev->RecordLock, Irql);
            Dev->RecordOwner = Stack->FileObject;
        }
        Dev->RecordStatus = STATUS_PENDING;
        KeClearEvent(&Dev->RecordDone);
        InterlockedExchange(&Dev->RecordRequested, (LONG)Request);
        KeSetEvent(&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
        if (Dev->Stopping) { Status = STATUS_DEVICE_NOT_READY; goto done; }
        if (Wait) {
            ULONGLONG Due = KeQueryInterruptTime() + 100000000;
            while ((Dev->RecordStatus == STATUS_PENDING || Request != (ULONG)Dev->RecordActive) &&
                NT_SUCCESS(Dev->RecordStatus) && !Dev->Stopping) {
                KeClearEvent(&Dev->RecordDone);
                if ((Dev->RecordStatus != STATUS_PENDING && Request == (ULONG)Dev->RecordActive) ||
                    !NT_SUCCESS(Dev->RecordStatus) || Dev->Stopping) break;
                ULONGLONG Now = KeQueryInterruptTime();
                LARGE_INTEGER Timeout; Timeout.QuadPart = -(LONGLONG)(Due > Now ? Due - Now : 1);
                if (Now >= Due || KeWaitForSingleObject(&Dev->RecordDone, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS) {
                    InterlockedExchange(&Dev->RecordRequested, 0);
                    Status = STATUS_IO_TIMEOUT; goto done;
                }
            }
            if (Dev->Stopping) { Status = STATUS_DEVICE_NOT_READY; goto done; }
        } else Dev->RecordStatus = STATUS_SUCCESS;
    }
    ULONG Count = 0;
    if (Read) {
        if (Dev->RecordOwner != Stack->FileObject) { Status = STATUS_ACCESS_DENIED; goto done; }
        KIRQL Irql; KeAcquireSpinLock(&Dev->RecordLock, &Irql);
        Count = min(Dev->RecordCount, min(Output - sizeof(SIA_RECORD_STATE), 16384u)) & ~3u;
        ULONG First = min(Count, SIA_RECORD_BUFFER_BYTES - Dev->RecordTail);
        PUCHAR Target = (PUCHAR)Irp->AssociatedIrp.SystemBuffer + sizeof(SIA_RECORD_STATE);
        RtlCopyMemory(Target, Dev->RecordPcm + Dev->RecordTail, First);
        if (First < Count) RtlCopyMemory(Target + First, Dev->RecordPcm, Count - First);
        Dev->RecordTail = (Dev->RecordTail + Count) % SIA_RECORD_BUFFER_BYTES;
        Dev->RecordCount -= Count;
        KeReleaseSpinLock(&Dev->RecordLock, Irql);
    }
    SIA_RECORD_STATE State = { SIA_RECORD_ABI, (ULONG)Dev->RecordActive, Dev->RecordStatus, Count };
    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &State, sizeof(State));
    *Bytes = sizeof(State) + Count;
    Status = STATUS_SUCCESS;
done:
    KeReleaseMutex(&VoiceLock, FALSE);
    return Status;
}
