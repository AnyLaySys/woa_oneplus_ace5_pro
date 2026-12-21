#include <ntifs.h>
#include "sia9177.h"
#include "../platform/smem.h"

#define SMEM_PHYS               0x81D00000ull
#define SMEM_SIZE               0x00200000u
#define SMEM_TOC_MAGIC          0x434F5424u
#define SMEM_PART_MAGIC         0x54525024u
#define SMEM_CANARY             0xA5A5u
#define TCSR_MUTEX_PHYS         0x01F43000ull
#define IPCC_PHYS               0x00406000ull
#define IPCC_SEND_ID            0x0Cu
#define IPCC_CLIENT_LPASS       3u
#define IPCC_SIGNAL_GLINK       0u
#define IPCC_SIGNAL_SMP2P       2u

#define SMP2P_MAGIC             0x504D5324u
#define SMP2P_IN_ITEM           443u
#define SMP2P_OUT_ITEM          429u
#define SMP2P_ITEM_SIZE         0x154u

#define GLINK_DESC_ITEM         478u
#define GLINK_TX_ITEM           479u
#define GLINK_RX_ITEM           480u
#define GLINK_CMD_VERSION       0u
#define GLINK_CMD_VERSION_ACK   1u
#define GLINK_CMD_OPEN          2u
#define GLINK_CMD_CLOSE         3u
#define GLINK_CMD_OPEN_ACK      4u
#define GLINK_CMD_INTENT        5u
#define GLINK_CMD_RX_DONE       6u
#define GLINK_CMD_RX_INTENT_REQ 7u
#define GLINK_CMD_INTENT_REQ_ACK 8u
#define GLINK_CMD_TX_DATA       9u
#define GLINK_CMD_CLOSE_ACK     11u
#define GLINK_CMD_TX_DATA_CONT  12u
#define GLINK_CMD_READ_NOTIF    13u
#define GLINK_CMD_RX_DONE_REUSE 14u
#define GLINK_CMD_SIGNALS       15u
#define GLINK_FEATURES          1u
#define GLINK_AUDIO_LCID        1u
#define GLINK_LOCAL_INTENTS     16u
#define GLINK_LOCAL_INTENT_SIZE 2048u

#define APM_CMD_GET_SPF_STATE   0x01001021u
#define APM_CMD_RSP_SPF_STATE   0x02001007u

/* Read the firmware's ADSP fatal reason without sending any DSP command. */
NTSTATUS SiaDspDiagnostics(PIRP Irp, PULONG Bytes) {
    PIO_STACK_LOCATION Stack=IoGetCurrentIrpStackLocation(Irp);
    if(Stack->Parameters.DeviceIoControl.InputBufferLength)return STATUS_INVALID_PARAMETER;
    if(Stack->Parameters.DeviceIoControl.OutputBufferLength<528)return STATUS_BUFFER_TOO_SMALL;
    PUCHAR Out=Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(Out,528);*(ULONG *)Out=1;*(ULONG *)(Out+4)=423;
    PHYSICAL_ADDRESS Physical;Physical.QuadPart=SMEM_PHYS;
    PUCHAR Smem=MmMapIoSpaceEx(Physical,SMEM_SIZE,PAGE_READONLY|PAGE_NOCACHE);
    if(!Smem)return STATUS_INSUFFICIENT_RESOURCES;
    ULONG Address=0,Length=0,Toc=SMEM_SIZE-0x1000;
    if(SiaRead32(Smem,Toc)==SMEM_TOC_MAGIC){
        ULONG Count=min(SiaRead32(Smem,Toc+8),64u);
        for(ULONG I=0;I<Count && !Address;I++){
            ULONG Entry=Toc+32+I*48;
            ULONG Hosts=SiaRead32(Smem,Entry+12);
            if(Hosts!=0xfffefffeu && Hosts!=0x00020000u && Hosts!=0x00000002u)continue;
            ULONG Base=SiaRead32(Smem,Entry),Size=SiaRead32(Smem,Entry+4);
            if(Base>SMEM_SIZE || Size>SMEM_SIZE-Base || Size<32 || SiaRead32(Smem,Base)!=SMEM_PART_MAGIC)continue;
            ULONG End=min(SiaRead32(Smem,Base+12),Size),Cursor=32;
            while(Cursor<=End && End-Cursor>=16){
                ULONG Header=SiaRead32(Smem,Base+Cursor),Data=SiaRead32(Smem,Base+Cursor+4);
                ULONG Pads=SiaRead32(Smem,Base+Cursor+8),PadData=Pads&0xffffu,PadHeader=Pads>>16;
                if((Header&0xffffu)!=SMEM_CANARY || PadData>Data || PadHeader>End-Cursor-16 || Data>End-Cursor-16-PadHeader)break;
                if((Header>>16)==423){Address=Base+Cursor+16+PadHeader;Length=Data-PadData;break;}
                Cursor+=16+PadHeader+Data;
            }
        }
    }
    /* Version 11 firmware stores common items in the legacy global heap. */
    if(!Address){
        ULONG Entry=0xd0u+423u*16u;
        ULONG Base=SiaRead32(Smem,Entry+4),Size=SiaRead32(Smem,Entry+8);
        if(SiaRead32(Smem,Entry)==1 && !(SiaRead32(Smem,Entry+12)&~3u) && Base<SMEM_SIZE && Size<=SMEM_SIZE-Base){Address=Base;Length=Size;}
    }
    if(Address){
        ULONG N=0;for(;N<min(Length,511u);N++){
            UCHAR C=READ_REGISTER_UCHAR(Smem+Address+N);if(!C)break;Out[16+N]=C;
        }
        *(ULONG *)(Out+8)=N;
    }
    MmUnmapIoSpace(Smem,SMEM_SIZE);*Bytes=528;return STATUS_SUCCESS;
}

static
USHORT
Rd16 (
    _In_ PUCHAR Base,
    _In_ ULONG Offset
    )
{
    return READ_REGISTER_USHORT ((volatile USHORT *)(Base + Offset));
}

static
VOID
Wr16 (
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ USHORT Value
    )
{
    WRITE_REGISTER_USHORT ((volatile USHORT *)(Base + Offset), Value);
}

static
PUCHAR
SiaSmemFind (
    _In_ PSIA_LINK Link,
    _In_ ULONG Wanted,
    _Out_opt_ ULONG *Size
    )
{
    ULONG Free = SiaRead32 (Link->Smem, Link->Partition + 12);
    ULONG Cursor = 32;

    while (Cursor + 16 <= Free && Cursor + 16 <= Link->PartitionSize) {
        ULONG Base = Link->Partition + Cursor;
        ULONG ItemSize = SiaRead32 (Link->Smem, Base + 4);
        USHORT PadData = Rd16 (Link->Smem, Base + 8);
        USHORT PadHdr = Rd16 (Link->Smem, Base + 10);

        if (Rd16 (Link->Smem, Base) != SMEM_CANARY) {
            return NULL;
        }
        if (Rd16 (Link->Smem, Base + 2) == Wanted) {
            if (Size != NULL) {
                *Size = ItemSize - PadData;
            }
            return Link->Smem + Base + 16 + PadHdr;
        }
        Cursor += 16 + PadHdr + ItemSize;
    }
    return NULL;
}

static
PUCHAR
SiaSmemAlloc (
    _In_ PSIA_LINK Link,
    _In_ ULONG Item,
    _In_ ULONG Size
    )
{
    PUCHAR Found;
    ULONG Free;
    ULONG Cached;
    ULONG Aligned = (Size + 7) & ~7u;
    ULONG Base;
    ULONG Existing;
    PLATFORM_LOCK_GUARD Guard = { 0 };
    if (!PlatformSmemLock (Link->Mutex, &Guard, 100000u)) {
        return NULL;
    }
    Found = SiaSmemFind (Link, Item, &Existing);
    if (Found != NULL) {
        if (Existing < Size) Found = NULL;
    } else {
        Free = SiaRead32 (Link->Smem, Link->Partition + 12);
        Cached = SiaRead32 (Link->Smem, Link->Partition + 16);
        if (Free + 16 + Aligned <= Cached) {
            Base = Link->Partition + Free;
            Wr16 (Link->Smem, Base, SMEM_CANARY);
            Wr16 (Link->Smem, Base + 2, (USHORT)Item);
            SiaWrite32 (Link->Smem, Base + 4, Aligned);
            Wr16 (Link->Smem, Base + 8, (USHORT)(Aligned - Size));
            Wr16 (Link->Smem, Base + 10, 0);
            SiaWrite32 (Link->Smem, Base + 12, 0);
            KeMemoryBarrier ();
            SiaWrite32 (Link->Smem, Link->Partition + 12, Free + 16 + Aligned);
            Found = Link->Smem + Base + 16;
        }
    }
    PlatformSmemUnlock (Link->Mutex, &Guard);
    return Found;
}

static
VOID
SiaKick (
    _In_ PSIA_LINK Link,
    _In_ ULONG Signal
    )
{
    KeMemoryBarrier ();
    SiaWrite32 (Link->Ipcc, IPCC_SEND_ID, (IPCC_CLIENT_LPASS << 16) | Signal);
}

static
VOID
SiaFifoRead (
    _In_ PSIA_LINK Link,
    _In_ ULONG Offset,
    _Out_writes_bytes_ (Length) UCHAR *Data,
    _In_ ULONG Length
    )
{
    ULONG Index;
    ULONG Word;

    for (Index = 0; Index < Length; Index += 4) {
        Word = SiaRead32 (Link->RxFifo, ((Offset + Index) % Link->RxLength) & ~3u);
        RtlCopyMemory (Data + Index, &Word, min (4u, Length - Index));
    }
}

static
BOOLEAN
SiaGlinkSend (
    _In_ PSIA_LINK Link,
    _In_reads_bytes_ (Length) const UCHAR *Data,
    _In_ ULONG Length
    )
{
    ULONG Head = SiaRead32 (Link->Desc, 4);
    ULONG Tail = SiaRead32 (Link->Desc, 0);
    ULONG Avail = (Tail <= Head) ? Link->TxLength - Head + Tail : Tail - Head;
    ULONG Padded = (Length + 7) & ~7u;
    ULONG Index;
    ULONG Word;

    if (Link->TxLength < 32 || Head >= Link->TxLength || Tail >= Link->TxLength) {
        return FALSE;
    }
    if (Avail < Padded + 16) {
        return FALSE;
    }
    for (Index = 0; Index < Padded; Index += 4) {
        Word = 0;
        if (Index < Length) {
            RtlCopyMemory (&Word, Data + Index, min (4u, Length - Index));
        }
        SiaWrite32 (Link->TxFifo, (Head + Index) % Link->TxLength, Word);
    }
    KeMemoryBarrier ();
    SiaWrite32 (Link->Desc, 4, (Head + Padded) % Link->TxLength);
    SiaKick (Link, IPCC_SIGNAL_GLINK);
    return TRUE;
}

static
BOOLEAN
SiaGlinkCmd (
    _In_ PSIA_LINK Link,
    _In_ USHORT Cmd,
    _In_ USHORT Param1,
    _In_ ULONG Param2
    )
{
    const ULONG Msg[] = { (ULONG)Cmd | ((ULONG)Param1 << 16), Param2 };
    return SiaGlinkSend (Link, (const UCHAR *)Msg, sizeof (Msg));
}

static VOID
SiaGlinkIntent (PSIA_LINK Link, ULONG Channel, ULONG Iid, ULONG Size)
{
    const ULONG Intent[] = { GLINK_CMD_INTENT | (Channel << 16), 1, Size, Iid };
    SiaGlinkSend (Link, (const UCHAR *)Intent, sizeof (Intent));
}

static VOID
SiaGlinkRequestAudio (PSIA_LINK Link)
{
    static const CHAR Name[] = "adsp_apps";
    UCHAR Msg[8 + sizeof (Name)];
    if (Link->AudioOpening) return;
    *(USHORT UNALIGNED *)(Msg + 0) = GLINK_CMD_OPEN;
    *(USHORT UNALIGNED *)(Msg + 2) = GLINK_AUDIO_LCID;
    *(ULONG UNALIGNED *)(Msg + 4) = sizeof (Name);
    RtlCopyMemory (Msg + 8, Name, sizeof (Name));
    Link->AudioOpening = SiaGlinkSend (Link, Msg, sizeof (Msg));
}

static VOID
SiaGlinkOpenAudio (PSIA_LINK Link, ULONG Rcid)
{
    Link->AudioRcid = Rcid;
    SiaGlinkCmd (Link, GLINK_CMD_OPEN_ACK, (USHORT)Rcid, 0);
    SiaGlinkRequestAudio (Link);
    for (ULONG Index = 1; Index <= GLINK_LOCAL_INTENTS; Index++)
        SiaGlinkIntent (Link, GLINK_AUDIO_LCID, Index, GLINK_LOCAL_INTENT_SIZE);
}

static
VOID
SiaIntentAdd (
    _In_ PSIA_LINK Link,
    _In_ ULONG Iid,
    _In_ ULONG Size
    )
{
    ULONG Index;

    for (Index = 0; Index < Link->IntentCount; Index++) {
        if (Link->IntentIid[Index] == Iid) {
            Link->IntentSize[Index] = Size;
            Link->IntentFree[Index] = TRUE;
            return;
        }
    }
    if (Link->IntentCount < SIA_REMOTE_INTENTS) {
        Link->IntentIid[Link->IntentCount] = Iid;
        Link->IntentSize[Link->IntentCount] = Size;
        Link->IntentFree[Link->IntentCount] = TRUE;
        Link->IntentCount++;
    }
}

static
VOID
SiaIntentReturn (
    _In_ PSIA_LINK Link,
    _In_ ULONG Iid,
    _In_ BOOLEAN Reuse
    )
{
    ULONG Index;

    for (Index = 0; Index < Link->IntentCount; Index++) {
        if (Link->IntentIid[Index] == Iid) {
            if (Reuse) {
                Link->IntentFree[Index] = TRUE;
            } else {
                Link->IntentCount--;
                Link->IntentIid[Index] = Link->IntentIid[Link->IntentCount];
                Link->IntentSize[Index] = Link->IntentSize[Link->IntentCount];
                Link->IntentFree[Index] = Link->IntentFree[Link->IntentCount];
            }
            return;
        }
    }
}

static
VOID
SiaQueuePush (
    _In_ PSIA_LINK Link,
    _In_ ULONG Offset,
    _In_ ULONG Length
    )
{
    ULONG Next = (Link->QueueHead + 1) % SIA_GPR_QUEUE;

    if (Next == Link->QueueTail || Length > SIA_GPR_MAX) {
        return;
    }
    SiaFifoRead (Link, Offset, Link->Queue[Link->QueueHead].Data, (Length + 3) & ~3u);
    Link->Queue[Link->QueueHead].Length = Length;
    Link->QueueHead = Next;
}

#include "bt-cp.inc"
#include "ufcs-core.inc"
#include "charge-usb.inc"
#include "../qcom-ucm/glink.h"
#include "usb.inc"
#include "..\qcom-sensors\see.inc"
#include "..\qcom-sensors\rpc.inc"

VOID
SiaLinkPoll (
    _In_ PSIA_DEVICE Dev
    )
{
    PSIA_LINK Link = Dev->Link;
    UCHAR Msg[8];
    UCHAR Name[64];
    ULONG Head;
    ULONG Tail;
    ULONG Avail;
    ULONG Size;
    USHORT Cmd;
    USHORT Param1;
    ULONG Param2;
    ULONG Index;
    ULONG Messages;

    if (Link == NULL || Link->Desc == NULL) {
        return;
    }
    QchVoocIrq(Dev);
    if (Link->RxFifo == NULL) {
        Link->RxFifo = SiaSmemFind (Link, GLINK_RX_ITEM, &Link->RxLength);
        if (Link->RxFifo == NULL || Link->RxLength < 32) {
            Link->RxFifo = NULL;
            return;
        }
    }

    if (!Dev->Stopping && !Link->Charge.Closing && Link->VersionReady) {
        RpcPoll(Link);
        if(Link->PowerHeld){SiaUsbPoll(Link);SeePoll(Link);}
    }
    for (Messages = 0; Messages < 128; Messages++) {
        Head = SiaRead32 (Link->Desc, 12);
        Tail = SiaRead32 (Link->Desc, 8);
        if (Head >= Link->RxLength || Tail >= Link->RxLength) {
            return;
        }
        Avail = (Head < Tail) ? Link->RxLength - Tail + Head : Head - Tail;
        if (Avail < 8) {
            return;
        }
        SiaFifoRead (Link, Tail, Msg, 8);
        Cmd = *(USHORT UNALIGNED *)(Msg + 0);
        Param1 = *(USHORT UNALIGNED *)(Msg + 2);
        Param2 = *(ULONG UNALIGNED *)(Msg + 4);
        Size = 8;
        ULONG Frame[2] = {0};
        if (Cmd == GLINK_CMD_OPEN) Size = 8 + (((Param2 & 0xffff) + 7) & ~7u);
        else if (Cmd == GLINK_CMD_INTENT) {
            if (Param2 > (Link->RxLength - 8) / 8) return;
            Size = 8 + Param2 * 8;
        } else if (Cmd == GLINK_CMD_TX_DATA || Cmd == GLINK_CMD_TX_DATA_CONT) {
            if (Avail < 16) return;
            SiaFifoRead (Link, Tail + 8, (UCHAR *)Frame, sizeof (Frame));
            if (Frame[0] > Link->RxLength - 16) return;
            Size = (16 + Frame[0] + 7) & ~7u;
        }
        if (Avail < Size) return;
        ULONG Cid=BtCpHandle(Link,Cmd,Param1,Param2,Tail,Frame)?BT_CP_CID:RpcHandle(Link,Cmd,Param1,Param2,Tail,Frame)?RPC_CID:SeeHandle(Link,Cmd,Param1,Param2,Tail,Frame)?SEE_CID:0;
        if (Cid || SiaUsbHandle (Link, Cmd, Param1, Param2, Tail, Frame)) {
            SiaWrite32 (Link->Desc, 8, (Tail + Size) % Link->RxLength);
            if(Cid && (Cmd==GLINK_CMD_TX_DATA || Cmd==GLINK_CMD_TX_DATA_CONT) && !Frame[1])SiaGlinkCmd(Link,GLINK_CMD_RX_DONE_REUSE,(USHORT)Cid,Param2);
            continue;
        }
        switch (Cmd) {
        case GLINK_CMD_VERSION:
            SiaGlinkCmd (Link, GLINK_CMD_VERSION_ACK, 1, GLINK_FEATURES & Param2);
            break;
        case GLINK_CMD_VERSION_ACK:
            if (Param1 == 1 && Param2 == GLINK_FEATURES) {
                Link->VersionReady = TRUE;
                if (Link->AudioRcid) SiaGlinkOpenAudio (Link, Link->AudioRcid);
                else SiaGlinkRequestAudio (Link);
            }
            break;
        case GLINK_CMD_OPEN: {
            ULONG Length = min (Param2 & 0xffff, sizeof (Name) - 1);
            SiaFifoRead (Link, Tail + 8, Name, Length);
            Name[Length] = 0;
            if (strcmp ((const char *)Name, "adsp_apps") == 0) {
                Link->AudioRcid = Param1;
                if (Link->VersionReady) SiaGlinkOpenAudio (Link, Param1);
            }
            break;
        }
        case GLINK_CMD_CLOSE:
            SiaGlinkCmd (Link, GLINK_CMD_CLOSE_ACK, Param1, 0);
            if (Param1 == Link->AudioRcid) { Link->AudioRcid = 0; Link->IntentCount = 0; }
            break;
        case GLINK_CMD_CLOSE_ACK:
            if (Param1 == GLINK_AUDIO_LCID) { Link->AudioOpenAcked = FALSE; Link->AudioOpening = FALSE; }
            break;
        case GLINK_CMD_OPEN_ACK:
            if (Param1 == GLINK_AUDIO_LCID) {
                Link->AudioOpenAcked = TRUE;
            }
            break;
        case GLINK_CMD_INTENT:
            if (Link->AudioRcid != 0 && Param1 == Link->AudioRcid) {
                for (Index = 0; Index < Param2; Index++) {
                    SiaFifoRead (Link, Tail + 8 + Index * 8, Name, 8);
                    SiaIntentAdd (Link, *(ULONG UNALIGNED *)(Name + 4), *(ULONG UNALIGNED *)Name);
                }
            }
            break;
        case GLINK_CMD_RX_DONE:
        case GLINK_CMD_RX_DONE_REUSE:
            if (Link->AudioRcid != 0 && Param1 == Link->AudioRcid) {
                SiaIntentReturn (Link, Param2, Cmd == GLINK_CMD_RX_DONE_REUSE);
            }
            break;
        case GLINK_CMD_RX_INTENT_REQ:
            if (Link->AudioRcid != 0 && Param1 == Link->AudioRcid) {
                SiaGlinkIntent (Link, GLINK_AUDIO_LCID, 100, max (Param2, GLINK_LOCAL_INTENT_SIZE));
                SiaGlinkCmd (Link, GLINK_CMD_INTENT_REQ_ACK, GLINK_AUDIO_LCID, 1);
            }
            break;
        case GLINK_CMD_TX_DATA:
        case GLINK_CMD_TX_DATA_CONT:
            if (Link->AudioRcid != 0 && Param1 == Link->AudioRcid) {
                if (Frame[1] == 0 && Cmd != GLINK_CMD_TX_DATA_CONT)
                    SiaQueuePush (Link, Tail + 16, Frame[0]);
                SiaWrite32 (Link->Desc, 8, (Tail + Size) % Link->RxLength);
                SiaGlinkCmd (Link, GLINK_CMD_RX_DONE_REUSE, GLINK_AUDIO_LCID, Param2);
                continue;
            }
            break;
        case GLINK_CMD_READ_NOTIF:
            SiaWrite32 (Link->Desc, 8, (Tail + Size) % Link->RxLength);
            SiaKick (Link, IPCC_SIGNAL_GLINK);
            continue;
        case GLINK_CMD_SIGNALS:
        case GLINK_CMD_INTENT_REQ_ACK:
            break;
        default:
            break;
        }
        SiaWrite32 (Link->Desc, 8, (Tail + Size) % Link->RxLength);
    }
}

NTSTATUS
SiaGprSendRaw (
    _In_ PSIA_DEVICE Dev,
    _In_reads_bytes_ (Length) const UCHAR *Packet,
    _In_ ULONG Length
    )
{
    PSIA_LINK Link = Dev->Link;
    UCHAR Msg[16 + SIA_GPR_MAX];
    ULONG Index;
    ULONG Tries;

    if (Link == NULL || !Link->AudioOpenAcked || !Link->AudioRcid || Length > SIA_GPR_MAX) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    for (Tries = 0; Tries < 2000; Tries++) {
        if (!Link->AudioOpenAcked || !Link->AudioRcid) return STATUS_DEVICE_NOT_CONNECTED;
        for (Index = 0; Index < Link->IntentCount; Index++) {
            if (Link->IntentFree[Index] && Link->IntentSize[Index] >= Length) {
                break;
            }
        }
        if (Index < Link->IntentCount) {
            break;
        }
        SiaLinkPoll (Dev);
        SiaSleep (1);
    }
    if (Index >= Link->IntentCount) {
        return STATUS_DEVICE_BUSY;
    }
    ULONG Rcid = Link->AudioRcid, Iid = Link->IntentIid[Index];
    Link->IntentFree[Index] = FALSE;
    *(USHORT UNALIGNED *)(Msg + 0) = GLINK_CMD_TX_DATA;
    *(USHORT UNALIGNED *)(Msg + 2) = GLINK_AUDIO_LCID;
    *(ULONG UNALIGNED *)(Msg + 4) = Iid;
    *(ULONG UNALIGNED *)(Msg + 8) = Length;
    *(ULONG UNALIGNED *)(Msg + 12) = 0;
    RtlCopyMemory (Msg + 16, Packet, Length);
    for (Tries = 0; Tries < 1000; Tries++) {
        if (!Link->AudioOpenAcked || Link->AudioRcid != Rcid) return STATUS_DEVICE_NOT_CONNECTED;
        if (SiaGlinkSend (Link, Msg, 16 + Length)) {
            return STATUS_SUCCESS;
        }
        SiaLinkPoll (Dev);
        SiaSleep (1);
    }
    for (Index = 0; Index < Link->IntentCount; Index++)
        if (Link->IntentIid[Index] == Iid) { Link->IntentFree[Index] = TRUE; break; }
    return STATUS_DEVICE_BUSY;
}

BOOLEAN
SiaGprPop (
    _In_ PSIA_DEVICE Dev,
    _Out_ SIA_GPR_PACKET *Packet
    )
{
    PSIA_LINK Link = Dev->Link;

    if (Link == NULL || Link->QueueTail == Link->QueueHead) {
        return FALSE;
    }
    RtlCopyMemory (Packet, &Link->Queue[Link->QueueTail], sizeof (*Packet));
    Link->QueueTail = (Link->QueueTail + 1) % SIA_GPR_QUEUE;
    return TRUE;
}

static NTSTATUS SiaLinkRequest(PSIA_DEVICE Dev,const UCHAR *Packet,ULONG Size,ULONG Reply,ULONG Timeout,ULONG *Value)
{
    const ULONG UNALIGNED *Request=(const ULONG UNALIGNED*)Packet;SIA_GPR_PACKET Rsp;
    NTSTATUS Status=SiaGprSendRaw(Dev,Packet,Size);
    if(!NT_SUCCESS(Status))return Status;
    ULONGLONG Due=KeQueryInterruptTime()+(ULONGLONG)Timeout*10000;
    do {
        if(Dev->Stopping && Reply==APM_CMD_RSP_SPF_STATE)return STATUS_CANCELLED;
        SiaLinkPoll(Dev);
        while(SiaGprPop(Dev,&Rsp)) {
            if(Rsp.Length<SIA_GPR_HEADER)continue;
            const ULONG UNALIGNED *H=(const ULONG UNALIGNED*)Rsp.Data;
            ULONG Header=(Rsp.Data[0]>>4)*4;
            if(Header<SIA_GPR_HEADER || Header>Rsp.Length || Rsp.Length-Header<(Value?4u:8u) ||
               H[2]!=Request[3] || H[3]!=Request[2] || H[4]!=Request[4])continue;
            const ULONG UNALIGNED *Data=(const ULONG UNALIGNED*)(Rsp.Data+Header);
            if(H[5]==Reply) {
                if(Value){*Value=Data[0];return STATUS_SUCCESS;}
                return Data[1]?STATUS_DEVICE_NOT_READY:STATUS_SUCCESS;
            }
            if(H[5]==0x02001005 && Rsp.Length-Header>=8 && Data[0]==Request[5] && Data[1])return STATUS_DEVICE_NOT_READY;
        }
        SiaSleep(1);
    }while(KeQueryInterruptTime()<Due);
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS SiaLinkPower(PSIA_DEVICE Dev,BOOLEAN Enable)
{
    const ULONG Payload[]={0,0,0,20,2,0x08001032,4,0,1};UCHAR Packet[SIA_GPR_HEADER+sizeof(Payload)];
    SiaGprHeader(Packet,sizeof(Packet),0x5355,2,0x5055,Enable?0x0100100Fu:0x01001010u);
    RtlCopyMemory(Packet+SIA_GPR_HEADER,Payload,sizeof(Payload));
    NTSTATUS Status=SiaLinkRequest(Dev,Packet,sizeof(Packet),Enable?0x02001002u:0x02001003u,2000,NULL);
    if(NT_SUCCESS(Status))Dev->Link->PowerHeld=Enable;
    return Status;
}

NTSTATUS
SiaLinkStart (
    _In_ PSIA_DEVICE Dev
    )
{
    PSIA_LINK Link;
    PHYSICAL_ADDRESS Physical;
    ULONG Toc;
    ULONG Count;
    ULONG Index;
    ULONG Tick;
    UCHAR Packet[24];

    Link = (PSIA_LINK)ExAllocatePool2 (POOL_FLAG_NON_PAGED, sizeof (SIA_LINK), 'kniS');
    if (Link == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Dev->Link = Link;Link->Charge.Device=Dev;Link->Charge.VoocReady=Dev->VoocInterrupt!=NULL;RpcStart(Dev);
    NTSTATUS channel=UsbChannel(&Link->Port);
    if(!NT_SUCCESS(channel))return channel;
    Link->Query=ExRegisterCallback(Link->Port,QueryRole,Link);
    if(!Link->Query)return STATUS_INSUFFICIENT_RESOURCES;
    Physical.QuadPart = SMEM_PHYS;
    Link->Smem = (PUCHAR)MmMapIoSpaceEx (Physical, SMEM_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Physical.QuadPart = TCSR_MUTEX_PHYS;
    Link->Mutex = (PUCHAR)MmMapIoSpaceEx (Physical, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Physical.QuadPart = IPCC_PHYS;
    Link->Ipcc = (PUCHAR)MmMapIoSpaceEx (Physical, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Link->Smem == NULL || Link->Mutex == NULL || Link->Ipcc == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Toc = SMEM_SIZE - 0x1000;
    if (SiaRead32 (Link->Smem, Toc) != SMEM_TOC_MAGIC) {
        return STATUS_DEVICE_NOT_READY;
    }
    Count = SiaRead32 (Link->Smem, Toc + 8);
    for (Index = 0; Index < Count && Index < 64; Index++) {
        ULONG Entry = Toc + 32 + Index * 48;
        USHORT Host0 = Rd16 (Link->Smem, Entry + 12);
        USHORT Host1 = Rd16 (Link->Smem, Entry + 14);
        if ((Host0 == 0 && Host1 == 2) || (Host0 == 2 && Host1 == 0)) {
            Link->Partition = SiaRead32 (Link->Smem, Entry);
            Link->PartitionSize = SiaRead32 (Link->Smem, Entry + 4);
        }
    }
    if (Link->Partition == 0 || SiaRead32 (Link->Smem, Link->Partition) != SMEM_PART_MAGIC) {
        return STATUS_DEVICE_NOT_READY;
    }

    Link->In = SiaSmemFind (Link, SMP2P_IN_ITEM, &Link->InSize);
    Link->Out = SiaSmemAlloc (Link, SMP2P_OUT_ITEM, SMP2P_ITEM_SIZE);
    if (Link->Out == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (SiaRead32 (Link->Out, 0) != SMP2P_MAGIC) {
        for (Index = 0; Index < SMP2P_ITEM_SIZE; Index += 4) {
            SiaWrite32 (Link->Out, Index, 0);
        }
        SiaWrite32 (Link->Out, 0, SMP2P_MAGIC);
        Wr16 (Link->Out, 8, 0);
        Wr16 (Link->Out, 10, 2);
        Wr16 (Link->Out, 12, 16);
        Wr16 (Link->Out, 14, 0);
        KeMemoryBarrier ();
        SiaWrite32 (Link->Out, 4, (1u << 8) | ((Link->In != NULL && READ_REGISTER_UCHAR (Link->In + 4) != 0) ? READ_REGISTER_UCHAR (Link->In + 4) : 2u));
    }
    SiaKick (Link, IPCC_SIGNAL_SMP2P);

    Link->Desc = SiaSmemFind (Link, GLINK_DESC_ITEM, &Count);
    Link->TxFifo = SiaSmemFind (Link, GLINK_TX_ITEM, &Link->TxLength);
    if (Link->Desc == NULL || Link->TxFifo == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }
    // Negotiate before opening either channel; retain the shared FIFO cursors.
    SiaGlinkCmd (Link, GLINK_CMD_VERSION, 1, GLINK_FEATURES);

    for (Tick = 0; Tick < 3000 && !(Link->AudioOpenAcked && Link->IntentCount > 0); Tick++) {
        if (Dev->Stopping != 0) {
            return STATUS_CANCELLED;
        }
        SiaLinkPoll (Dev);
        if (!(Link->AudioOpenAcked && Link->IntentCount > 0)) SiaSleep (1);
    }
    if (!Link->AudioOpenAcked || Link->IntentCount == 0) {
        return STATUS_IO_TIMEOUT;
    }

    ULONGLONG Due = KeQueryInterruptTime() + 60000000;
    for (Count = 0; KeQueryInterruptTime() < Due; Count++) {
        ULONG State;
        if(Dev->Stopping)return STATUS_CANCELLED;
        SiaGprHeader (Packet, sizeof (Packet), 1, 1, 0x5A + Count, APM_CMD_GET_SPF_STATE);
        NTSTATUS Status=SiaLinkRequest(Dev,Packet,sizeof(Packet),APM_CMD_RSP_SPF_STATE,200,&State);
        if(Status==STATUS_CANCELLED)return Status;
        if(NT_SUCCESS(Status) && State==1)return SiaLinkPower(Dev,TRUE);
        SiaSleep (1);
    }
    return STATUS_DEVICE_NOT_READY;
}

VOID
SiaLinkStop (
    _In_ PSIA_DEVICE Dev
    )
{
    PSIA_LINK Link = Dev->Link;
    if(Link){Link->Charge.Closing=TRUE;Link->Charge.Command=ChargeNone;QchVoocStop(Link);QchScRelease(Link);}

    if (Link == NULL) {
        return;
    }
    RpcStop(Dev);
    if(Link->BtCp.Opening)SiaGlinkCmd(Link,GLINK_CMD_CLOSE,BT_CP_CID,0);
    if(Link->See.Rcid)SiaGlinkCmd(Link,GLINK_CMD_CLOSE,SEE_CID,0);
    SeeReset(STATUS_DEVICE_NOT_CONNECTED);
    if (Link->Charge.Bridge==2 && (Link->Charge.Running || Link->Charge.UfcsStarted || Link->Charge.OffMask)) {
        QchOff(Link);
        for(ULONG Tick=0;Tick<2*QchControlMs && Link->Charge.Phase!=91 && Link->Charge.Phase!=92;Tick++){
            SiaUsbPoll(Link);SiaLinkPoll(Dev);SiaSleep(1);
        }
    }
    for(ULONG Tick=0;Tick<QchControlMs && Link->Charge.BypassState;Tick++){
        SiaUsbPoll(Link);SiaLinkPoll(Dev);SiaSleep(1);
    }
    if (Link->Usb.Acked && Link->Usb.Rcid) {
        OtgShutdown (&Link->Usb.Otg, KeQueryInterruptTime () / 10000);
        for (ULONG Tick = 0; Tick < 3000 && (OtgActive (&Link->Usb.Otg) || Link->Usb.Otg.Touched); Tick++) {
            SiaUsbPoll (Link); SiaLinkPoll (Dev); SiaSleep (1);
        }
        SiaGlinkCmd (Link, GLINK_CMD_CLOSE, SIA_USB_LCID, 0);
    }
    if (Link->AudioOpenAcked) {
        SiaLinkPower(Dev,FALSE);
        SiaGlinkCmd (Link, GLINK_CMD_CLOSE, GLINK_AUDIO_LCID, 0);
        for (ULONG Tick = 0; Tick < 100 && Link->AudioOpenAcked; Tick++) { SiaLinkPoll (Dev); SiaSleep (1); }
    }
    if (Link->Ipcc != NULL) {
        MmUnmapIoSpace (Link->Ipcc, PAGE_SIZE);
    }
    if (Link->Mutex != NULL) {
        MmUnmapIoSpace (Link->Mutex, PAGE_SIZE);
    }
    if (Link->Smem != NULL) {
        MmUnmapIoSpace (Link->Smem, SMEM_SIZE);
    }
    if(Link->Query){ExUnregisterCallback(Link->Query);SetRole(Link,UsbDetached);}
    if(Link->Port)ObDereferenceObject(Link->Port);
    ExFreePoolWithTag (Link, 'kniS');
    Dev->Link = NULL;
}
