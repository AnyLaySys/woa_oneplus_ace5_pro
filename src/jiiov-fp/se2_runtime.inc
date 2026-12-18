static ULONG ChannelStates(GPI_CHANNEL *c) {
    return HSP_C0_CHSTATE(GpiSpiRead(&c->Window, HSP_CH_CNTXT(0))) |
           (HSP_C0_CHSTATE(GpiSpiRead(&c->Window, HSP_CH_CNTXT(1))) << 4) |
           (HSP_C0_CHSTATE(GpiSpiRead(&c->Window, HSP_EV_CNTXT)) << 8);
}

static NTSTATUS CycleStart(JFP_NATIVE *n, const GPI_SPI_RINGS *rings) {
    JFP_CYCLE *t = &n->Cycle;
    WDFDEVICE dev = n->Provider.Device;
    t->Stage = 2;
    ULONG w = 0;
    NTSTATUS status = ReadBoardSettings(dev, "JWIN", &w);
    if (!NT_SUCCESS(status) || w != n->WindowBase) return STATUS_DEVICE_CONFIGURATION_ERROR;
    n->ClockPending = TRUE;
    status = ReadBoardSettings(dev, "JENA", &t->Clock);
    if (!NT_SUCCESS(status) || t->Clock != 1) return STATUS_DEVICE_NOT_READY;
    t->Stage = 3;
    t->Revision = READ_REGISTER_ULONG((PULONG)(n->Engine + 0x68));
    if (((t->Revision >> 8) & 255) != 1 ||
        READ_REGISTER_ULONG((PULONG)(n->Engine + 0x64)) != 1 ||
        (READ_REGISTER_ULONG((PULONG)(n->Engine + 0x40)) & 0x1001))
        return STATUS_DEVICE_NOT_READY;
    t->Dma = READ_REGISTER_ULONG((PULONG)(n->Engine + 0x258));
    t->Gsi = READ_REGISTER_ULONG((PULONG)(n->Engine + 0xe18));
    status = ReadBoardSettings(dev,"JPIN",&t->Pins);
    if (!NT_SUCCESS(status)) return status;
    t->Stage = 4;
    t->Before = ChannelStates(&n->Channel);
    if (t->Before) return STATUS_DEVICE_BUSY;
    status = GpiChannelStart(&n->Channel, 2, rings);
    t->Running = ChannelStates(&n->Channel);
    if (!NT_SUCCESS(status)) return status;
    t->Stage = 5;
    t->Scratch = GpiSpiRead(&n->Channel.Window,HSP_CH_SCRATCH(0));
    if (t->Running != 0x122 || (t->Scratch & 0xff) != 0x12 ||
        (GpiSpiRead(&n->Channel.Window,HSP_CH_SCRATCH(1)) & 0xff) != 0x12)
        return STATUS_IO_DEVICE_ERROR;
    t->Stage = 6;
    return STATUS_SUCCESS;
}

static NTSTATUS NativeStart(PVOID hardware, const GPI_SPI_RINGS *rings) {
    JFP_NATIVE *n = hardware;
    if (!n->Prepared) return STATUS_DEVICE_NOT_READY;

    if (rings->EvPhys.QuadPart < 0x80000000LL ||
        rings->EvPhys.QuadPart > 0x100000000LL - JFP_SE2_ARENA_SIZE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    NTSTATUS route = JfpCheckQupRoute();
    if (!NT_SUCCESS(route)) return route;
    return CycleStart(n,rings);
}

static NTSTATUS NativeStop(PVOID hardware) {
    JFP_NATIVE *n = hardware;
    NTSTATUS status = GpiChannelStop(&n->Channel);
    JFP_CYCLE *t = &n->Cycle;
    t->Stop = (ULONG)status;
    t->Uncertain = n->Channel.CommandUncertain;
    t->Masks = n->Channel.MasksSaved;
    if (t->Stage >= 4) t->After = ChannelStates(&n->Channel);
    if (!NT_SUCCESS(status)) return status;
    RtlZeroMemory(&n->Channel.Rings, sizeof(n->Channel.Rings));
    if (n->ClockPending) {
        for (ULONG i=0; i<3; ++i) {
            status = ReadBoardSettings(n->Provider.Device, "JREL", &t->Released);
            if (status == STATUS_SUCCESS && t->Released == 1) break;
        }
        if (status != STATUS_SUCCESS || t->Released != 1) return STATUS_IO_DEVICE_ERROR;
        n->ClockPending = FALSE;
        status = ReadBoardSettings(n->Provider.Device, "JCBK", &t->Branch);
    }
    return status;
}

NTSTATUS JfpNativeRelease(JFP_NATIVE *n) {
    NTSTATUS status = JfpSe2Recover(&n->Provider);
    if (!NT_SUCCESS(status)) return status;
    n->Prepared = FALSE;
    if (n->Provider.Dma) WdfObjectDelete(n->Provider.Dma);
    if (n->Channel.Window.Base) MmUnmapIoSpace(n->Channel.Window.Base, n->Channel.Window.Size);
    if (n->Engine) MmUnmapIoSpace(n->Engine, 0x4000);
    RtlZeroMemory(n, sizeof(*n));
    return STATUS_SUCCESS;
}

NTSTATUS JfpNativePrepare(JFP_NATIVE *n, WDFDEVICE device, WDFCMRESLIST resources) {
    if (n->Prepared || n->Engine) return STATUS_INVALID_DEVICE_STATE;

    ULONG pins = 0;

    PHYSICAL_ADDRESS se = {0}, channel = {0};
    for (ULONG i=0; i<WdfCmResourceListGetCount(resources); ++i) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(resources, i);
        if (!r || r->Type != CmResourceTypeMemory) return STATUS_DEVICE_CONFIGURATION_ERROR;
        if (r->ShareDisposition != CmResourceShareDeviceExclusive)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        if (r->u.Memory.Start.QuadPart==0xf128000 && r->u.Memory.Length==0x4000 && !(pins&1)) {
            pins |= 1;
            continue;
        }
        if (r->u.Memory.Start.QuadPart==0xf14e000 && r->u.Memory.Length==0x1000 && !(pins&2)) {
            pins |= 2;
            continue;
        }
        if (
            r->u.Memory.Length != 0x4000 || (r->u.Memory.Start.QuadPart & 0x3fff))
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        LONGLONG base = r->u.Memory.Start.QuadPart;
        if (base == 0xa88000 && !se.QuadPart) se = r->u.Memory.Start;
        else if (base == 0xa1c000 && !channel.QuadPart)
            channel = r->u.Memory.Start;
        else return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (!se.QuadPart || !channel.QuadPart) return STATUS_DEVICE_CONFIGURATION_ERROR;
    JFP_SE2_PROVIDER *p = &n->Provider;
    ULONG selected = 0;
    NTSTATUS status = ReadBoardSettings(device, "JWIN", &selected);
    if (!NT_SUCCESS(status)) return status;
    if (selected != channel.QuadPart) return STATUS_DEVICE_CONFIGURATION_ERROR;
    n->WindowBase = selected;
    ULONG version=0,address=0;
    if (pins!=3 || ReadBoardSettings(device,"JG03",&version)!=STATUS_SUCCESS ||
        version!=0x03010001 || ReadBoardSettings(device,"JLD0",&address)!=STATUS_SUCCESS ||
        address!=0x41800) return STATUS_DEVICE_CONFIGURATION_ERROR;
    p->Config.Go=HSP_SPI_CMD_DUPLEX;
    WDF_DMA_ENABLER_CONFIG dma;
    WDF_DMA_ENABLER_CONFIG_INIT(&dma, WdfDmaProfileScatterGather64Duplex, JFP_SE2_ARENA_SIZE);
    dma.AddressWidthOverride = 32;
    status = WdfDmaEnablerCreate(device, &dma, WDF_NO_OBJECT_ATTRIBUTES, &p->Dma);
    if (!NT_SUCCESS(status)) return status;
    n->Engine = MmMapIoSpaceEx(se, 0x4000, PAGE_READONLY | PAGE_NOCACHE);
    n->Channel.Window.Size = 0x4000;
    n->Channel.Window.Base = MmMapIoSpaceEx(channel, 0x4000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!n->Engine || !n->Channel.Window.Base) {
        JfpNativeRelease(n);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    p->Window = n->Channel.Window;
    p->Device = device;
    p->Hardware = n;
    p->Start = NativeStart;
    p->Stop = NativeStop;

    status = JfpSe2BindLocal(p);
    if (!NT_SUCCESS(status)) {
        JfpNativeRelease(n);
        return status;
    }
    n->Prepared = TRUE;
    return STATUS_SUCCESS;
}
