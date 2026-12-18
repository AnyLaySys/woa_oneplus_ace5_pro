#pragma once
#include "se2_interface.h"
#include "gpi_identity.h"

typedef struct {
    GPI_SPI_RINGS Rings;
    JFP_GPI_SESSION Transfer;
} JFP_SE2_SESSION;

static NTSTATUS JfpSe2Initialize(JFP_SE2_SESSION *session, const JFP_SE2_RESOURCES *r) {

    if (r->Wrapper != 1 || r->Engine != 2 || r->BitsPerWord != 8 ||
        (r->Config.Go & 0x1fu) != HSP_SPI_CMD_DUPLEX ||
        !r->Window.Base || ((ULONG_PTR)r->Window.Base & 3) ||
        r->Window.Size < GPI_SPI_ERROR + sizeof(ULONG) ||
        !r->Cpu || ((ULONG_PTR)r->Cpu & 3) || r->Length < JFP_SE2_ARENA_SIZE ||
        r->Dma.QuadPart <= 0 || (ULONGLONG)r->Dma.QuadPart > MAXULONG - (JFP_SE2_ARENA_SIZE - 1) ||
        (r->Dma.QuadPart & (HSP_EV_BYTES - 1))) return STATUS_DEVICE_CONFIGURATION_ERROR;
    enum { JFP_OFFSET_TX = HSP_EV_BYTES, JFP_OFFSET_RX = JFP_OFFSET_TX + HSP_TX_BYTES,
           JFP_OFFSET_OUT = JFP_OFFSET_RX + HSP_RX_BYTES, JFP_OFFSET_IN = JFP_OFFSET_OUT + HSP_DATA_BYTES };
    C_ASSERT(JFP_OFFSET_IN + HSP_DATA_BYTES <= JFP_SE2_ARENA_SIZE);
    GPI_SPI_RINGS *rings = &session->Rings;
    RtlZeroMemory(r->Cpu, JFP_SE2_ARENA_SIZE);
    rings->EvVirt = r->Cpu;
    rings->EvPhys = r->Dma;
    rings->EvWp = HSP_EV_ELEMS - 1;
    rings->TxVirt = r->Cpu + JFP_OFFSET_TX;
    rings->TxPhys.QuadPart = r->Dma.QuadPart + JFP_OFFSET_TX;
    rings->RxVirt = r->Cpu + JFP_OFFSET_RX;
    rings->RxPhys.QuadPart = r->Dma.QuadPart + JFP_OFFSET_RX;
    rings->TxData = r->Cpu + JFP_OFFSET_OUT;
    rings->TxDataAddress.QuadPart = r->Dma.QuadPart + JFP_OFFSET_OUT;
    rings->RxData = r->Cpu + JFP_OFFSET_IN;
    rings->RxDataAddress.QuadPart = r->Dma.QuadPart + JFP_OFFSET_IN;
    session->Transfer.Rings = rings;
    session->Transfer.Window = r->Window;
    session->Transfer.Config = r->Config;
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

static NTSTATUS JfpSe2Create(JFP_SE2_INTERFACE *bus, LARGE_INTEGER connection,
                             JFP_SE2_SESSION *session) {
    JFP_SE2_RESOURCES r = {0};
    PVOID lease = NULL;
    RtlZeroMemory(session, sizeof(*session));
    if (bus->Header.Version != JFP_SE2_VERSION || bus->Header.Size < sizeof(*bus) ||
        !bus->Acquire || !bus->Start || !bus->Release) return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS status = bus->Acquire(bus->Header.Context, connection, JFP_SE2_ARENA_SIZE,
                                   &lease, &r);
    if (!NT_SUCCESS(status)) return status;
    if (!lease) return STATUS_INVALID_DEVICE_STATE;
    status = JfpSe2Initialize(session, &r);
    if (NT_SUCCESS(status)) status = bus->Start(lease, &session->Rings);
    if (!NT_SUCCESS(status)) {
        NTSTATUS cleanup = bus->Release(lease);
        RtlZeroMemory(session, sizeof(*session));
        return NT_SUCCESS(cleanup) ? status : cleanup;
    }
    session->Transfer.Context = lease;
    session->Transfer.Finish = bus->Release;
    return STATUS_SUCCESS;
}
