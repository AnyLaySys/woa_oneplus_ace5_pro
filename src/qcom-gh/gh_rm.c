/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gh_rm.c - Gunyah resource manager RPC over the message queues.
 *
 * The RM speaks a small framed RPC protocol on a pair of Gunyah message
 * queues. Every message starts with an 8-byte header:
 *
 *     u8  api;     0x21 = API version 1 (low nibble), 2 header words (high
 *                  nibble). The kernel writes the same value as
 *                  RM_RPC_API_VERSION | RM_RPC_HEADER_WORDS; the probe that
 *                  was verified on this device sent 0x21 in byte 0.
 *     u8  type;    low 2 bits: 1 request, 2 reply, 3 notification,
 *                  0 continuation; bits 7:2: number of continuations
 *     u16 seq;     request/reply correlation
 *     u32 msg_id;  0x5100xxxx / 0x5600xxxx
 *
 * Replies add a 4-byte err_code (the RM status) before the payload. Large
 * replies are split into continuation fragments, each carrying the same
 * header and at most GH_MSGQ_MAX_MSG - 8 payload bytes.
 *
 * Requests are serialised: the RM answers in order and the kernel driver has
 * exactly one caller in flight, so a single global queue lock is enough.
 */

#include <ntddk.h>

#include "gh.h"

#define RM_RPC_API_VERSION       0x21
#define RM_RPC_HDR_SIZE          8
#define RM_RPC_REPLY_HDR_SIZE    12

#define RM_RPC_TYPE_MASK         0x3
#define RM_RPC_TYPE_REQUEST      0x1
#define RM_RPC_TYPE_CONTINUATION 0x0
#define RM_RPC_TYPE_REPLY        0x2
#define RM_RPC_TYPE_NOTIF        0x3

#define RM_RPC_FRAG_MASK         0xfc
#define RM_RPC_FRAG_SHIFT        2

/* RM status codes (enum gh_rm_error). */
#define RM_STATUS_OK             0
#define RM_STATUS_UNIMPLEMENTED  0xffffffffUL

typedef struct _RM_HEADER {
    UCHAR Api;
    UCHAR Type;
    USHORT Sequence;
    ULONG32 MessageId;
} RM_HEADER, *PRM_HEADER;

static VOID GhRmBuildHeader(PUCHAR Buffer, UCHAR Type, USHORT Sequence,
                            ULONG32 MessageId)
{
    PRM_HEADER Header = (PRM_HEADER)Buffer;

    Header->Api = RM_RPC_API_VERSION;
    Header->Type = Type;
    Header->Sequence = Sequence;
    Header->MessageId = MessageId;
}

/*
 * Poll for a reply matching Sequence. Notifications and unrelated replies are
 * consumed and discarded: this driver owns the RX queue outright and nothing
 * else can be waiting on it.
 */
static NTSTATUS GhRmReceive(GH_VM *Vm, USHORT Sequence, ULONG32 MessageId,
                            PVOID Reply, ULONG32 ReplyCapacity,
                            PULONG32 ReplySize, PULONG32 RmStatus,
                            ULONG32 TimeoutMs)
{
    LARGE_INTEGER Interval;
    ULONG64 TicksRemaining;
    PUCHAR Buffer;
    NTSTATUS Status = STATUS_IO_TIMEOUT;
    ULONG32 ExpectedFragments = 0;
    ULONG32 FragmentsReceived = 0;
    ULONG32 PayloadLength = 0;
    BOOLEAN HaveReply = FALSE;

    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, GH_MSGQ_MAX_MSG, GH_TAG);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Interval.QuadPart = -10000LL; /* 1 ms */
    TicksRemaining = TimeoutMs;

    while (TicksRemaining > 0) {
        ULONG32 Received = 0;
        BOOLEAN NotEmpty = FALSE;

        Status = GhMsgqRecv(Vm->RxCapId, Buffer, GH_MSGQ_MAX_MSG, &Received,
                            &NotEmpty);
        if (Status == STATUS_NO_MORE_ENTRIES) {
            KeDelayExecutionThread(KernelMode, FALSE, &Interval);
            TicksRemaining--;
            Status = STATUS_IO_TIMEOUT;
            continue;
        }
        if (!NT_SUCCESS(Status)) {
            break;
        }

        /* Likewise: the hypervisor wrote the message, we are about to read
         * it back through the same mapping. */
        KeMemoryBarrier();

        /* A queue can hand back anything the firmware wrote; never trust a
         * length that cannot describe a message we sent. */
        if (Received < RM_RPC_HDR_SIZE || Received > GH_MSGQ_MAX_MSG) {
            continue;
        }

        {
            PRM_HEADER Header = (PRM_HEADER)Buffer;
            ULONG32 Fragments = (Header->Type & RM_RPC_FRAG_MASK) >>
                                RM_RPC_FRAG_SHIFT;

            if (Header->Api != RM_RPC_API_VERSION) {
                continue;
            }

            switch (Header->Type & RM_RPC_TYPE_MASK) {
            case RM_RPC_TYPE_REPLY:
                if (Header->Sequence != Sequence ||
                    Header->MessageId != MessageId) {
                    /* A stale or unrelated reply: drop it. */
                    continue;
                }
                if (Received < RM_RPC_REPLY_HDR_SIZE) {
                    continue;
                }
                {
                    PUCHAR ReplyHeader = Buffer + RM_RPC_HDR_SIZE;
                    ULONG32 Status32 = ((ULONG32)ReplyHeader[0]) |
                                       ((ULONG32)ReplyHeader[1] << 8) |
                                       ((ULONG32)ReplyHeader[2] << 16) |
                                       ((ULONG32)ReplyHeader[3] << 24);
                    ULONG32 Chunk = Received - RM_RPC_REPLY_HDR_SIZE;

                    /* A reply for the right sequence with the wrong message
                     * id means the queue desynchronised (usually a late reply
                     * to a timed-out call). Drop it rather than reassembling
                     * a franken-message. */
                    if (Header->MessageId != MessageId) {
                        continue;
                    }

                    *RmStatus = Status32;
                    ExpectedFragments = Fragments;
                    FragmentsReceived = 0;
                    PayloadLength = 0;

                    if (Chunk > ReplyCapacity) {
                        Chunk = ReplyCapacity;
                    }
                    if (Chunk && Reply != NULL) {
                        RtlCopyMemory(Reply, ReplyHeader + 4, Chunk);
                    }
                    PayloadLength = Chunk;
                    HaveReply = TRUE;

                    if (ExpectedFragments == 0) {
                        *ReplySize = PayloadLength;
                        Status = STATUS_SUCCESS;
                        goto done;
                    }
                }
                break;

            case RM_RPC_TYPE_CONTINUATION:
                /* Continuations must belong to the reply we are assembling:
                 * a stale frame from an earlier, timed-out call can carry the
                 * same message id but a different sequence. */
                if (!HaveReply || Header->MessageId != MessageId ||
                    Header->Sequence != Sequence) {
                    continue;
                }
                if (FragmentsReceived >= ExpectedFragments) {
                    continue;
                }
                {
                    ULONG32 Chunk = Received - RM_RPC_HDR_SIZE;

                    if (PayloadLength >= ReplyCapacity) {
                        continue;
                    }
                    if (Chunk > ReplyCapacity - PayloadLength) {
                        Chunk = ReplyCapacity - PayloadLength;
                    }
                    if (Chunk && Reply != NULL) {
                        RtlCopyMemory((PUCHAR)Reply + PayloadLength,
                                      Buffer + RM_RPC_HDR_SIZE, Chunk);
                    }
                    PayloadLength += Chunk;
                    FragmentsReceived++;

                    if (FragmentsReceived >= ExpectedFragments) {
                        *ReplySize = PayloadLength;
                        Status = STATUS_SUCCESS;
                        goto done;
                    }
                }
                break;

            case RM_RPC_TYPE_NOTIF:
            default:
                /* Notifications are only interesting to a notifier client;
                 * drain them and keep waiting. */
                continue;
            }
        }
    }

done:
    ExFreePoolWithTag(Buffer, GH_TAG);
    return Status;
}

static NTSTATUS GhRmSend(GH_VM *Vm, ULONG32 MessageId, PVOID Request,
                         ULONG32 RequestSize, USHORT Sequence, ULONG32 TimeoutMs)
{
    PUCHAR Buffer;
    PUCHAR Payload;
    ULONG32 Remaining = RequestSize;
    ULONG32 Sent = 0;
    ULONG32 Continuations;
    NTSTATUS Status = STATUS_SUCCESS;

    LARGE_INTEGER Interval = { .QuadPart = -10000 };
    ULONG64 Deadline = KeQueryInterruptTime() + (ULONG64)TimeoutMs * 10000;
    ULONG32 FrameSize = Vm->TxMsgSize ? min(Vm->TxMsgSize, GH_MSGQ_MAX_MSG) : GH_MSGQ_MAX_MSG;
    if (FrameSize <= RM_RPC_HDR_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }
    ULONG32 MaxPayload = FrameSize - RM_RPC_HDR_SIZE;
    Continuations = RequestSize ? (RequestSize - 1) / MaxPayload : 0;
    if (Continuations > GH_RM_MAX_FRAGMENTS) {
        return STATUS_BUFFER_OVERFLOW;
    }

    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, GH_MSGQ_MAX_MSG, GH_TAG);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Payload = (PUCHAR)Request;

    for (;;) {
        ULONG32 Chunk = min(Remaining, MaxPayload);

        if (Sent == 0) {
            GhRmBuildHeader(Buffer,
                            (UCHAR)((RM_RPC_TYPE_REQUEST) |
                                    ((Continuations << RM_RPC_FRAG_SHIFT) &
                                     RM_RPC_FRAG_MASK)),
                            Sequence, MessageId);
        } else {
            GhRmBuildHeader(Buffer,
                            (UCHAR)((RM_RPC_TYPE_CONTINUATION) |
                                    ((Continuations << RM_RPC_FRAG_SHIFT) &
                                     RM_RPC_FRAG_MASK)),
                            Sequence, MessageId);
        }

        if (Chunk) {
            RtlCopyMemory(Buffer + RM_RPC_HDR_SIZE, Payload + Sent, Chunk);
        }

        /* The message queue reads the payload from our (non-cached) buffer,
         * so the stores must be visible to the hypervisor before the call. */
        KeMemoryBarrier();

        /* Wake RM before the final fragment in case the queue fills. */
        for (;;) {
            Status = GhMsgqSend(Vm->TxCapId, Buffer, RM_RPC_HDR_SIZE + Chunk, TRUE, NULL);
            if (Status != STATUS_BUFFER_TOO_SMALL) {
                break;
            }
            if (KeQueryInterruptTime() >= Deadline) {
                Status = STATUS_IO_TIMEOUT;
                break;
            }
            KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        }
        if (!NT_SUCCESS(Status)) {
            break;
        }

        Sent += Chunk;
        Remaining -= Chunk;
        if (Remaining == 0) {
            break;
        }
    }

    ExFreePoolWithTag(Buffer, GH_TAG);
    return Status;
}

NTSTATUS GhRmCall(GH_VM *Vm, ULONG32 MessageId, PVOID Request,
                  ULONG32 RequestSize, PVOID Reply, ULONG32 ReplyCapacity,
                  PULONG32 ReplySize, PULONG32 RmStatus, ULONG32 TimeoutMs,
                  PBOOLEAN Submitted)
{
    KIRQL OldIrql;
    USHORT Sequence;
    NTSTATUS Status;

    *Submitted = FALSE;
    if (ReplySize != NULL) {
        *ReplySize = 0;
    }
    if (RmStatus != NULL) {
        *RmStatus = RM_STATUS_UNIMPLEMENTED;
    }

    if (Vm->TxCapId == 0 || Vm->RxCapId == 0) {
        return STATUS_DEVICE_NOT_READY;
    }

    if (TimeoutMs == 0) {
        TimeoutMs = GH_RM_DEFAULT_TIMEOUT_MS;
    }

    /*
     * Sequence numbers are 16 bits and the RM echoes them unchanged. The
     * spin lock keeps two callers from interleaving a request and a reply;
     * it is never held across a blocking wait.
     */
    KeAcquireSpinLock(&Vm->QueueLock, &OldIrql);
    Sequence = (USHORT)(Vm->NextSequence++);
    KeReleaseSpinLock(&Vm->QueueLock, OldIrql);

    Status = GhRmSend(Vm, MessageId, Request, RequestSize, Sequence, TimeoutMs);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    *Submitted = TRUE;
    return GhRmReceive(Vm, Sequence, MessageId, Reply, ReplyCapacity, ReplySize,
                       RmStatus, TimeoutMs);
}

/*
 * Drain anything left in the RX queue, e.g. notifications generated while a
 * previous call was in flight. Called before tearing down.
 */
VOID GhRmDrain(GH_VM *Vm)
{
    PUCHAR Buffer;
    ULONG32 Received;
    BOOLEAN NotEmpty;

    if (Vm->RxCapId == 0) {
        return;
    }

    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, GH_MSGQ_MAX_MSG, GH_TAG);
    if (Buffer == NULL) {
        return;
    }

    while (NT_SUCCESS(GhMsgqRecv(Vm->RxCapId, Buffer, GH_MSGQ_MAX_MSG,
                                 &Received, &NotEmpty))) {
        if (!NotEmpty) {
            break;
        }
    }

    ExFreePoolWithTag(Buffer, GH_TAG);
}
