static NTSTATUS AuVoiceControls(PSIA_DEVICE Dev, PSIA_AUDIO Au, ULONG Request) {
    /* The graph asset initializes Playback; only Receiver needs overrides. */
    static const USHORT Receiver[][2] = {
        {0x14, 0x9ba8}, {0x18, 0x1681}, {0x19, 0x2428}, {0x1b, 0x8366},
        {0x1c, 0x8ac0}, {0x20, 0x8321}, {0x2d, 0x12fc}, {0x2e, 0x635f}
    };
    if (!Au->VoiceControl) {
        BOOLEAN Speaker = (Request & SIA_VOICE_SPEAKER) != 0;
        NTSTATUS Status = SiaRegWrite(Dev, 0x6d, 0x13, 0x0381);
        if (!NT_SUCCESS(Status)) return Status;
        Status = SiaRegWrite(Dev, 0x6c, 0x13, 0x0380);
        if (!NT_SUCCESS(Status)) return Status;
        SiaSleep(2);
        for (ULONG I = 0; !Speaker && I < RTL_NUMBER_OF(Receiver); I++) {
            Status = SiaRegWrite(Dev, 0x6c, (UCHAR)Receiver[I][0], Receiver[I][1]);
            if (!NT_SUCCESS(Status)) return Status;
        }
        Status = SiaRegWrite(Dev, 0x6c, 0x13, 0x0384);
        if (!NT_SUCCESS(Status)) return Status;
        if (Speaker) {
            Status = SiaRegWrite(Dev, 0x6d, 0x13, 0x0384);
            if (!NT_SUCCESS(Status)) return Status;
        }
    }
    SiaMicMute(Au->Mic, (Request & SIA_VOICE_MUTE) != 0);
    Au->VoiceControl = Request;
    return STATUS_SUCCESS;
}

/* Keep WaveRT positions moving while the DSP hardware belongs to the call. */
static VOID AuVoiceSilent(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    LONGLONG Now = AuNowMs(), Frames = (Now - Au->SilentAt) * 48;
    if (Frames <= 0) return;
    Au->SilentAt = Now;
    for (ULONG I = 0; I < 2; I++) {
        PSIA_PCM Pcm = &Dev->Stream[I];
        ULONG Size = Pcm->PcmSize;
        if (!(Dev->Running & (1u << I)) || !Size) {
            KeSetEvent(&Pcm->IdleEvent, IO_NO_INCREMENT, FALSE);
            continue;
        }
        ULONG Bytes = (ULONG)min(Frames, 48000) * (I ? SIA_CAPTURE_FRAME : SIA_PCM_FRAME);

        ULONGLONG Before = (ULONGLONG)InterlockedExchangeAdd64(&Pcm->PlayedBytes, Bytes);
        Pcm->ReadOffset = (ULONG)((Before + Bytes) % Size);
        Pcm->Status = STATUS_SUCCESS;
        AuNotify(Pcm, Before, Bytes);
        KeSetEvent(&Pcm->ReadyEvent, IO_NO_INCREMENT, FALSE);
    }
}

static BOOLEAN AuVoiceStep(PSIA_DEVICE Dev, PSIA_AUDIO Au) {
    ULONG Request = (ULONG)Dev->VoiceRequested;
    PSIA_FLOW Flow = &Au->Flow[0];
    if (Au->Voice && Flow->Blob &&
        (!(Request & SIA_VOICE_ACTIVE) || ((Request ^ Au->VoiceControl) & (SIA_VOICE_SIM2 | SIA_VOICE_SPEAKER)))) {
        Au->Current = 0;
        AuRecordStop(Dev, Au);
        AuStopFlow(Dev, Au);
        Au->Voice = FALSE;
        InterlockedExchange(&Dev->VoiceApplied, 0);
        Dev->VoiceStatus = STATUS_SUCCESS;
        if (!(Request & SIA_VOICE_ACTIVE)) KeSetEvent(&Dev->VoiceDone, IO_NO_INCREMENT, FALSE);
    }
    if (!(Request & SIA_VOICE_ACTIVE)) { Au->Voice = FALSE; return FALSE; }
    if (!Au->Voice && AuNowMs() < Dev->VoiceRetryAt) { AuVoiceSilent(Dev, Au); return TRUE; }
    if (!Flow->Blob || !Au->Voice) {
        for (ULONG I = 0; I < RTL_NUMBER_OF(Au->Flow); I++) {
            Au->Current = I;
            if (Au->Flow[I].Blob) AuStopFlow(Dev, Au);
            if (I >= 2) {
                Dev->Stream[I].Status = STATUS_DEVICE_BUSY;
                InterlockedAnd(&Dev->Running, ~(1L << I));
                KeSetEvent(&Dev->Stream[I].ReadyEvent, IO_NO_INCREMENT, FALSE);
            }
            if (I == 1 && (Dev->Running & (1u << I)) && Dev->Stream[I].Pcm)
                RtlZeroMemory(Dev->Stream[I].Pcm, Dev->Stream[I].PcmSize);
            if (!(Dev->Running & (1u << I))) KeSetEvent(&Dev->Stream[I].IdleEvent, IO_NO_INCREMENT, FALSE);
        }
        Au->Current = 0;
        Au->Voice = TRUE;
        Au->VoiceControl = 0;
        Au->VoicePersistEnd = 0;
        Au->VoiceGraphStarted = FALSE;
        Au->SilentAt = AuNowMs();
        Dev->VoiceStatus = STATUS_PENDING;
        NTSTATUS Status = AuLoadFlow(2 + ((Request & SIA_VOICE_SPEAKER) != 0), Flow);
        if (NT_SUCCESS(Status)) Status = SiaAmpsProbe(Dev);
        if (NT_SUCCESS(Status)) { AuPins(Dev, Au, TRUE); Status = AuClock(Dev, Au, TRUE); }
        if (NT_SUCCESS(Status)) Status = AuRouteClocks(Dev, Au, TRUE, FALSE);
        if (NT_SUCCESS(Status)) Status = SiaMicStart(Dev, &Au->Mic, AuService, Au);
        if (NT_SUCCESS(Status)) {
            AuReplay(Dev, Au);
            if (Flow->Failed || !Flow->Streaming) Status = NT_SUCCESS(Dev->VoiceStatus) ? STATUS_DEVICE_NOT_READY : Dev->VoiceStatus;
        }
        Au->Cleanup = FALSE;
        if (NT_SUCCESS(Status)) Status = AuVoiceControls(Dev, Au, Request);
        Dev->VoiceStatus = Status;
        if (!NT_SUCCESS(Status)) {
            AuStopFlow(Dev, Au);
            Au->Voice = FALSE;
            /* Retry on the worker, without blocking GLINK or sensor traffic. */
            Dev->VoiceRetryAt = AuNowMs() + 1000;
        } else InterlockedExchange(&Dev->VoiceApplied, (LONG)Request);
        KeSetEvent(&Dev->VoiceDone, IO_NO_INCREMENT, FALSE);
    } else if (Au->VoiceControl != Request) {
        Dev->VoiceStatus = AuVoiceControls(Dev, Au, Request);
        if (NT_SUCCESS(Dev->VoiceStatus)) InterlockedExchange(&Dev->VoiceApplied, (LONG)Request);
        KeSetEvent(&Dev->VoiceDone, IO_NO_INCREMENT, FALSE);
    }
    if (Au->Voice && Flow->Streaming && !Flow->Failed) AuRecordStep(Dev, Au);
    AuVoiceSilent(Dev, Au);
    return !Au->Retain;
}
