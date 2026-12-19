#include "wcn7861.h"

#define QRTR_PROTO_VER_1        1
#define QRTR_PROTO_VER_2        3

#define QRTR_TYPE_DATA          1
#define QRTR_TYPE_HELLO         2
#define QRTR_TYPE_NEW_SERVER    4
#define QRTR_TYPE_DEL_SERVER    5
#define QRTR_TYPE_RESUME_TX     7

#define QRTR_PORT_CTRL          0xFFFFFFFE
#define QRTR_PORT_CTRL_LEGACY   0xFFFF
#define QRTR_LOCAL_NODE         1
#define QRTR_CLIENT_PORT        0x4000

#define QMI_WLFW_SERVICE        0x45

#pragma pack(push, 1)
typedef struct _QRTR_HDR_V1 {
    ULONG   Version;
    ULONG   Type;
    ULONG   SrcNode;
    ULONG   SrcPort;
    ULONG   ConfirmRx;
    ULONG   Size;
    ULONG   DstNode;
    ULONG   DstPort;
} QRTR_HDR_V1;

typedef struct _QRTR_HDR_V2 {
    UCHAR   Version;
    UCHAR   Type;
    UCHAR   Flags;
    UCHAR   OptLen;
    ULONG   Size;
    USHORT  SrcNode;
    USHORT  SrcPort;
    USHORT  DstNode;
    USHORT  DstPort;
} QRTR_HDR_V2;

typedef struct _QRTR_CTRL {
    ULONG   Cmd;
    ULONG   Arg[4];
} QRTR_CTRL;
#pragma pack(pop)

C_ASSERT (sizeof (QRTR_HDR_V1) == 32);
C_ASSERT (sizeof (QRTR_HDR_V2) == 16);
C_ASSERT (sizeof (QRTR_CTRL) == 20);

static
NTSTATUS
QrtrSend (
    _In_ PWCN_DEVICE Dev,
    _In_ ULONG Type,
    _In_ ULONG SrcPort,
    _In_ ULONG DstNode,
    _In_ ULONG DstPort,
    _In_reads_bytes_ (Size) const VOID *Payload,
    _In_ ULONG Size
    )
{
    QRTR_HDR_V1 Hdr;
    NTSTATUS Status;

    Hdr.Version = QRTR_PROTO_VER_1;
    Hdr.Type = Type;
    Hdr.SrcNode = QRTR_LOCAL_NODE;
    Hdr.SrcPort = SrcPort;
    Hdr.ConfirmRx = 0;
    Hdr.Size = Size;
    Hdr.DstNode = DstNode;
    Hdr.DstPort = DstPort;
    Status = WcnMhiSend (Dev, &Hdr, sizeof (Hdr), Payload, Size);

    return Status;
}

static
VOID
QrtrSayHello (
    _In_ PWCN_DEVICE Dev,
    _In_ ULONG Node
    )
{
    QRTR_CTRL Ctrl;

    RtlZeroMemory (&Ctrl, sizeof (Ctrl));
    Ctrl.Cmd = QRTR_TYPE_HELLO;
    QrtrSend (Dev, QRTR_TYPE_HELLO, QRTR_PORT_CTRL, Node, QRTR_PORT_CTRL, &Ctrl, sizeof (Ctrl));
}

static
VOID
QrtrResumeTx (
    _In_ PWCN_DEVICE Dev,
    _In_ ULONG LocalPort,
    _In_ ULONG RemoteNode,
    _In_ ULONG RemotePort
    )
{
    QRTR_CTRL Ctrl;

    RtlZeroMemory (&Ctrl, sizeof (Ctrl));
    Ctrl.Cmd = QRTR_TYPE_RESUME_TX;
    Ctrl.Arg[0] = QRTR_LOCAL_NODE;
    Ctrl.Arg[1] = LocalPort;
    QrtrSend (Dev, QRTR_TYPE_RESUME_TX, LocalPort, RemoteNode, RemotePort, &Ctrl, sizeof (Ctrl));
}

NTSTATUS
WcnQrtrSendToService (
    _In_ PWCN_DEVICE Dev,
    _In_reads_bytes_ (Size) const VOID *Data,
    _In_ ULONG Size
    )
{
    if (!Dev->Qrtr.WlfwFound) {
        return STATUS_DEVICE_NOT_READY;
    }
    return QrtrSend (Dev, QRTR_TYPE_DATA, QRTR_CLIENT_PORT, Dev->Qrtr.WlfwNode, Dev->Qrtr.WlfwPort, Data, Size);
}

VOID
WcnQrtrStart (
    _In_ PWCN_DEVICE Dev
    )
{
    RtlZeroMemory (&Dev->Qrtr, sizeof (Dev->Qrtr));
}

VOID
WcnQrtrReceive (
    _In_ PWCN_DEVICE Dev,
    _In_reads_bytes_ (Length) const UCHAR *Data,
    _In_ ULONG Length
    )
{
    PWCN_QRTR Qrtr = &Dev->Qrtr;
    const QRTR_CTRL *Ctrl;
    const UCHAR *Payload;
    ULONG Version;
    ULONG Type;
    ULONG SrcNode;
    ULONG SrcPort;
    ULONG DstNode;
    ULONG DstPort;
    ULONG Size;
    ULONG HdrLength;
    BOOLEAN ConfirmRx;
    if (Length < sizeof (QRTR_HDR_V2) || (Length & 3) != 0) {

        return;
    }

    Version = Data[0];
    if (Version == QRTR_PROTO_VER_1 && Length >= sizeof (QRTR_HDR_V1)) {
        const QRTR_HDR_V1 *Hdr = (const QRTR_HDR_V1 *)Data;

        HdrLength = sizeof (QRTR_HDR_V1);
        Type = Hdr->Type;
        SrcNode = Hdr->SrcNode;
        SrcPort = Hdr->SrcPort;
        DstNode = Hdr->DstNode;
        DstPort = Hdr->DstPort;
        ConfirmRx = Hdr->ConfirmRx != 0;
        Size = Hdr->Size;
    } else if (Version == QRTR_PROTO_VER_2) {
        const QRTR_HDR_V2 *Hdr = (const QRTR_HDR_V2 *)Data;

        HdrLength = sizeof (QRTR_HDR_V2) + Hdr->OptLen;
        Type = Hdr->Type;
        SrcNode = Hdr->SrcNode;
        SrcPort = (Hdr->SrcPort == 0xFFFE) ? QRTR_PORT_CTRL : Hdr->SrcPort;
        DstNode = Hdr->DstNode;
        DstPort = (Hdr->DstPort == 0xFFFE) ? QRTR_PORT_CTRL : Hdr->DstPort;
        ConfirmRx = (Hdr->Flags & 1) != 0;
        Size = Hdr->Size;
    } else {

        return;
    }
    if (DstPort == QRTR_PORT_CTRL_LEGACY) {
        DstPort = QRTR_PORT_CTRL;
    }

    if (Size == 0 || HdrLength + Size > Length) {

        return;
    }
    Payload = Data + HdrLength;
    Ctrl = (const QRTR_CTRL *)Payload;

    switch (Type) {
    case QRTR_TYPE_HELLO:
        QrtrSayHello (Dev, SrcNode);
        break;

    case QRTR_TYPE_NEW_SERVER:
    case QRTR_TYPE_DEL_SERVER:
        if (Size < sizeof (QRTR_CTRL)) {
            break;
        }

        if (Type == QRTR_TYPE_NEW_SERVER && Ctrl->Arg[0] == QMI_WLFW_SERVICE && !Qrtr->WlfwFound) {
            Qrtr->WlfwFound = TRUE;
            Qrtr->WlfwNode = Ctrl->Arg[2];
            Qrtr->WlfwPort = Ctrl->Arg[3];
            WcnQmiServiceArrive (Dev);
        }
        break;

    case QRTR_TYPE_DATA:
        if (DstPort == QRTR_CLIENT_PORT) {
            WcnQmiReceive (Dev, Payload, Size);
        }
        if (ConfirmRx) {
            QrtrResumeTx (Dev, DstPort, SrcNode, SrcPort);
        }
        break;
    }
}
