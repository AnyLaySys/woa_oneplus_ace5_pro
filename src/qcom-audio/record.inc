/* AudioReach push endpoints never back-pressure the voice graph. TX is tapped
   before the encoder; RX is tapped after the decoder, before volume/mute. */
#define RECORD_SG 0xb000f001u
#define RECORD_CONTAINER 0xe000f001u
/* The push sink lends complete frames directly to its upstream MFC. A ring
   must contain a whole number of frames: 0x20000 left 32 bytes at the end of
   the first lap, so the next 480-byte frame could not be returned safely. */
#define RECORD_FRAME_US 5000u
#define RECORD_FRAME_BYTES 480u
#define RECORD_RING (RECORD_FRAME_BYTES * 256u)
#define RECORD_TX 0x40000u
#define RECORD_RX 0x60000u
#define RECORD_POS 0x3e000u
C_ASSERT(RECORD_RING % RECORD_FRAME_BYTES == 0);
C_ASSERT(RECORD_FRAME_BYTES == SIA_RECORD_RATE * 2u * RECORD_FRAME_US / 1000000u);
C_ASSERT(RECORD_TX + RECORD_RING <= RECORD_RX);
C_ASSERT(RECORD_RX + RECORD_RING <= SHM_SIZE);

static VOID AuRecordResult(PSIA_DEVICE Dev, ULONG Command, ULONG DspStatus, NTSTATUS Status) {
    KIRQL Irql; KeAcquireSpinLock(&Dev->RecordLock, &Irql);
    Dev->RecordDiagnostics.Command = Command;
    Dev->RecordDiagnostics.DspStatus = DspStatus;
    Dev->RecordDiagnostics.Status = Status;
    if (!NT_SUCCESS(Status) && NT_SUCCESS(Dev->RecordDiagnostics.FailureStatus)) {
        Dev->RecordDiagnostics.FailureCommand = Command;
        Dev->RecordDiagnostics.FailureDspStatus = DspStatus;
        Dev->RecordDiagnostics.FailureStatus = Status;
    }
    KeReleaseSpinLock(&Dev->RecordLock, Irql);
}

static NTSTATUS AuRecordCommand(PSIA_DEVICE Dev, PSIA_AUDIO Au, ULONG Opcode, const ULONG *Data, ULONG Bytes) {
    UCHAR Packet[40] = {0};
    AuShmWrite(Au, 0x10000u, (const UCHAR *)Data, Bytes);
    SiaGprHeader(Packet, sizeof(Packet), 0x20f0u, 1, 0x7e00u + (Opcode & 0xffu), Opcode);
    ULONGLONG Address = Au->DspAddress + 0x10000u;
    *(ULONG UNALIGNED *)(Packet + 24) = (ULONG)Address;
    *(ULONG UNALIGNED *)(Packet + 28) = (ULONG)(Address >> 32);
    *(ULONG UNALIGNED *)(Packet + 32) = Au->Handle;
    *(ULONG UNALIGNED *)(Packet + 36) = Bytes;
    ULONG DspStatus = 0;
    NTSTATUS Status = AuTransact(Dev, Au, Packet, sizeof(Packet), 0, 2000, &DspStatus, NULL);
    if (!NT_SUCCESS(Status)) Au->Retain = TRUE;
    else if (DspStatus) Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    AuRecordResult(Dev, Opcode, DspStatus, Status);
    return Status;
}

static NTSTATUS AuRecordGraphState(PSIA_DEVICE Dev, PSIA_AUDIO Au, ULONG Opcode) {
    const ULONG Payload[] = {1, 0x08001005u, 8, 0, 1, RECORD_SG};
    return AuRecordCommand(Dev, Au, Opcode, Payload, sizeof(Payload));
}

static NTSTATUS AuRecordOpen(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    static const ULONG Graph[] = {
        /* A normal audio recording subgraph avoids changing voice session ownership. */
        1, 0x08001001u, 48, 0, 1, RECORD_SG, 3,
        0x0800100eu, 4, 2, 0x0800100fu, 4, 2, 0x08001010u, 4, 2,
        /* Use the firmware's default frame length. The newer FRAME_SIZE
           property is not supported by all OEM AudioReach firmware. The ring
           fits complete 5, 10, 20 and 40 ms frames without that property. */
        1, 0x08001000u, 64, 0, 1, RECORD_CONTAINER, 4,
        0x08001011u, 8, 1, 0x0b001000u, /* generic container */
        0x08001013u, 4, 16384, 0x08001014u, 4, 2, 0x08001012u, 4, 1,
        1, 0x08001002u, 48, 0, 1, RECORD_SG, RECORD_CONTAINER, 4,
        0x07001015u, 0x7e01u, 0x07001007u, 0x7e02u,
        0x07001015u, 0x7e03u, 0x07001007u, 0x7e04u,
        1, 0x08001003u, 100, 0, 4,
        0x7e01u, 1, 0x08001015u, 8, 1, 1,
        0x7e02u, 1, 0x08001015u, 8, 1, 0,
        0x7e03u, 1, 0x08001015u, 8, 1, 1,
        0x7e04u, 1, 0x08001015u, 8, 1, 0, 0,
        1, 0x08001004u, 68, 0, 4,
        0x4286u, 5, 0x7e01u, 2, 0x7e01u, 1, 0x7e02u, 2,
        0x4561u, 3, 0x7e03u, 2, 0x7e03u, 1, 0x7e04u, 2, 0
    };
    /* Open first, so even a rejected config can be closed safely. */
    NTSTATUS Status = AuRecordCommand(Dev, Au, 0x01001000u, Graph, sizeof(Graph));
    if (!NT_SUCCESS(Status)) return Status;
    Au->RecordOpened = TRUE;
    ULONG Config[40] = {0}, Offset = 0;
    for (ULONG I = 0; I < 2; I++) {
        ULONG Mfc = 0x7e01u + I * 2, Sink = Mfc + 1;
        const ULONG Format[] = {Mfc, 0x08001024u, 12, 0, SIA_RECORD_RATE, 0x00010010u, 1, 0};
        RtlCopyMemory(Config + Offset, Format, sizeof(Format)); Offset += RTL_NUMBER_OF(Format);
        ULONGLONG Buffer = Au->DspAddress + (I ? RECORD_RX : RECORD_TX);
        ULONGLONG Position = Au->DspAddress + RECORD_POS + I * 64u;
        ULONG Shared[] = {Sink, 0x0800100au, 28, 0,
            (ULONG)Buffer, (ULONG)(Buffer >> 32), RECORD_RING, Au->Handle,
            (ULONG)Position, (ULONG)(Position >> 32), Au->Handle, 0};
        RtlCopyMemory(Config + Offset, Shared, sizeof(Shared)); Offset += RTL_NUMBER_OF(Shared);
    }
    AuShmWrite(Au, RECORD_POS, NULL, 128);
    AuShmWrite(Au, RECORD_TX, NULL, RECORD_RING);
    AuShmWrite(Au, RECORD_RX, NULL, RECORD_RING);
    Status = AuRecordCommand(Dev, Au, 0x01001006u, Config, Offset * sizeof(ULONG));
    if (NT_SUCCESS(Status)) Status = AuRecordGraphState(Dev, Au, 0x01001001u);
    if (NT_SUCCESS(Status)) Status = AuRecordGraphState(Dev, Au, 0x01001002u);
    if (NT_SUCCESS(Status)) {
        Au->RecordStarted = TRUE;
        Au->RecordRead[0] = Au->RecordRead[1] = 0;
        Au->RecordPending[0] = Au->RecordPending[1] = 0;
        Au->RecordWritten[0] = Au->RecordWritten[1] = 0;
        Au->RecordStartedAt = Au->RecordPollAt = AuNowMs();
        Au->RecordProgressAt[0] = Au->RecordProgressAt[1] = Au->RecordStartedAt;
    }
    return Status;
}

static NTSTATUS AuRecordPoll(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    LONGLONG Now = AuNowMs();
    if (Now - Au->RecordPollAt > 1000) return STATUS_DATA_OVERRUN;
    Au->RecordPollAt = Now;
    for (ULONG I = 0; I < 2; I++) {
        if (Now - Au->RecordProgressAt[I] > 3000) return STATUS_DEVICE_NOT_READY;
        ULONG Position = RECORD_POS + I * 64;
        ULONG Before = SiaRead32(Au->Shm, Position);
        ULONG Index = SiaRead32(Au->Shm, Position + 4);
        KeMemoryBarrier();
        if (!Before || Before != SiaRead32(Au->Shm, Position)) continue;
        if (Index >= RECORD_RING || (Index & 1)) return STATUS_DATA_ERROR;
        if (Index != Au->RecordWritten[I]) { Au->RecordWritten[I] = Index; Au->RecordProgressAt[I] = Now; }
        Au->RecordPending[I] = (Index + RECORD_RING - Au->RecordRead[I]) % RECORD_RING;
        if (Au->RecordPending[I] > RECORD_RING - 9600) return STATUS_DATA_OVERRUN;
    }
    ULONG Samples = min(min(Au->RecordPending[0], Au->RecordPending[1]) / 2, 960u);
    if (!Samples) {
        return STATUS_SUCCESS;
    }
    ULONG Bytes = Samples * 4;
    KIRQL Irql; KeAcquireSpinLock(&Dev->RecordLock, &Irql);
    if (Bytes > SIA_RECORD_BUFFER_BYTES - Dev->RecordCount) { KeReleaseSpinLock(&Dev->RecordLock, Irql); return STATUS_BUFFER_OVERFLOW; }
    for (ULONG N = 0; N < Samples; N++) {
        for (ULONG I = 0; I < 2; I++) {
            ULONG Index = Au->RecordRead[I], Base = I ? RECORD_RX : RECORD_TX;
            ULONG Word = SiaRead32(Au->Shm, Base + (Index & ~3u));
            USHORT Sample = (USHORT)(Word >> ((Index & 2u) * 8u));
            *(USHORT *)(Dev->RecordPcm + Dev->RecordHead) = Sample;
            Dev->RecordHead = (Dev->RecordHead + 2) % SIA_RECORD_BUFFER_BYTES;
            Au->RecordRead[I] = (Index + 2) % RECORD_RING;
        }
    }
    Dev->RecordCount += Bytes;
    KeReleaseSpinLock(&Dev->RecordLock, Irql);
    Au->RecordPending[0] -= Samples * 2;
    Au->RecordPending[1] -= Samples * 2;
    return STATUS_SUCCESS;
}

static VOID AuRecordStop(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    InterlockedExchange(&Dev->RecordRequested, 0);
    BOOLEAN Cleanup = Au->Cleanup;
    Au->Cleanup = TRUE;
    NTSTATUS Status = STATUS_SUCCESS;
    if (Au->RecordStarted) {
        Status = AuRecordGraphState(Dev, Au, 0x01001003u);
        if (NT_SUCCESS(Status)) Status = AuRecordPoll(Dev, Au);
    }
    if (Au->RecordOpened) {
        NTSTATUS Close = AuRecordGraphState(Dev, Au, 0x01001004u);
        if (NT_SUCCESS(Status)) Status = Close;
    }
    Au->RecordStarted = Au->RecordOpened = FALSE;
    Au->Cleanup = Cleanup;
    InterlockedExchange(&Dev->RecordActive, 0);
    if (Dev->RecordStatus >= 0) Dev->RecordStatus = Status;
    KeSetEvent(&Dev->RecordDone, IO_NO_INCREMENT, FALSE);
}

static VOID AuRecordStep(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    if (!Dev->RecordRequested) {
        if (Au->RecordOpened) AuRecordStop(Dev, Au);
        return;
    }
    if (!Au->RecordOpened) {
        Dev->RecordStatus = AuRecordOpen(Dev, Au);
        if (!NT_SUCCESS(Dev->RecordStatus)) { AuRecordStop(Dev, Au); return; }
        InterlockedExchange(&Dev->RecordActive, 1);
        KeSetEvent(&Dev->RecordDone, IO_NO_INCREMENT, FALSE);
    }
    NTSTATUS Status = AuRecordPoll(Dev, Au);
    if (!NT_SUCCESS(Status)) {
        AuRecordResult(Dev, 0, 0, Status);
        Dev->RecordStatus = Status; AuRecordStop(Dev, Au);
    }
}
