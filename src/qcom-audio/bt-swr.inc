// LPASS Bluetooth SoundWire master, CVSD at 8 kHz on slave ports 1 and 4.
#define BT_IRQ_MASK 0x406u

static BOOLEAN BtIsr(PKINTERRUPT Interrupt, PVOID Context)
{
    UNREFERENCED_PARAMETER(Interrupt);
    PSIA_DEVICE dev = Context;
    ULONG pending = SiaRead32(dev->BtBus, 0x5000) & BT_IRQ_MASK;
    if (!pending) return FALSE;
    SiaWrite32(dev->BtBus, 0x5008, pending);
    SiaWrite32(dev->BtBus, 0x5008, 0);
    KeInsertQueueDpc(&dev->BtDpc, NULL, NULL);
    return TRUE;
}

static VOID BtDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    KeSetEvent(&((PSIA_DEVICE)Context)->BtEvent, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS BtWait(PSIA_DEVICE dev, ULONG reg, ULONG mask, ULONG value)
{
    ULONGLONG deadline = KeQueryInterruptTime() + 3000000;
    while ((SiaRead32(dev->BtBus, reg) & mask) != value) {
        LARGE_INTEGER wait;
        wait.QuadPart = (LONGLONG)KeQueryInterruptTime() - (LONGLONG)deadline;
        if (wait.QuadPart >= 0) return STATUS_IO_TIMEOUT;
        KeWaitForSingleObject(&dev->BtEvent, Executive, KernelMode, FALSE, &wait);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS BtWrite(PSIA_DEVICE dev, PSIA_AUDIO au, ULONG device, ULONG reg, ULONG value)
{
    ULONG id = device == 15 && (reg == 0x60 || reg == 0x70) ? 15 : (au->BtCommand % 14 + 1);
    au->BtCommand = id;
    for (ULONG i = 0; ((SiaRead32(dev->BtBus, 0x5050) >> 8) & 31) >= 8; i++) {
        if (i == 50) return STATUS_IO_TIMEOUT;
        SiaSleep(1);
    }
    SiaWrite32(dev->BtBus, 0x5020, reg | (id << 16) | (device << 20) | (value << 24));
    if (id == 15) return BtWait(dev, 0x104c, 1, reg == 0x70);
    KeStallExecutionProcessor(150);
    return STATUS_SUCCESS;
}

static NTSTATUS BtBank(PSIA_DEVICE dev, PSIA_AUDIO au, ULONG bank, ULONG routes)
{
    for (ULONG route = 2; route <= 3; route++) {
        BOOLEAN mic = route == 3;
        BOOLEAN enable = (routes & (1u << route)) != 0;
        ULONG master = mic ? 0x1500 : 0x1100, port = mic ? 0x400 : 0x100;
        ULONG host = master + 0x24 + bank * 0x40, slave = port + 0x20 + bank * 0x10;
        const ULONG offsets[] = {0,2,3,4,5,6,8};
        const ULONG values[] = {enable,0xff,0xb,mic ? 0x14u : 0,0,0x1f,0};
        for (ULONG i = 0; i < (enable ? RTL_NUMBER_OF(offsets) : 1u); i++) {
            NTSTATUS status = BtWrite(dev, au, 1, slave + offsets[i], values[i]);
            if (!NT_SUCCESS(status)) return status;
        }
        if (enable) {
            NTSTATUS status = BtWrite(dev, au, 1, port + 3, 15);
            if (NT_SUCCESS(status)) status = BtWrite(dev, au, 1, port + 2, 0);
            if (NT_SUCCESS(status)) status = BtWrite(dev, au, 1, port + 0xd4, 0);
            if (!NT_SUCCESS(status)) return status;
            SiaWrite32(dev->BtBus, host + 0x18, 0xb);
            SiaWrite32(dev->BtBus, host + 4, 0);
            SiaWrite32(dev->BtBus, master + 0x2c, 15);
            SiaWrite32(dev->BtBus, host + 0x10, 0xf1);
        }
        SiaWrite32(dev->BtBus, master + 0x54, enable ? 3 : 0);
        SiaWrite32(dev->BtBus, host, (enable << 24) | (mic ? 0x14ff : 0xff));
    }
    SiaWrite32(dev->BtBus, bank ? 0x105c : 0x101c, routes ? 0x5001f : 0x2f0018);
    return STATUS_SUCCESS;
}

static NTSTATUS BtPorts(PSIA_DEVICE dev, PSIA_AUDIO au)
{
    ULONG routes = au->BtPorts;
    ULONG bank = (SiaRead32(dev->BtBus, 0x104c) & 1) ^ 1;
    NTSTATUS status = BtBank(dev, au, bank, routes);
    if (NT_SUCCESS(status)) status = BtWrite(dev, au, 15, bank ? 0x70 : 0x60, routes ? 31 : 24);
    if (NT_SUCCESS(status)) status = BtBank(dev, au, bank ^ 1, routes);
    return status;
}

static NTSTATUS BtStartPort(PSIA_DEVICE dev, PSIA_AUDIO au, ULONG route)
{
    if (!dev->BtBus) return STATUS_DEVICE_NOT_READY;
    NTSTATUS status;
    if (!au->BtPorts) {
        status = SiaHfpOpen(dev);
        HfpResult(dev,route,2,0,status);
        if (!NT_SUCCESS(status)) return status;
        status = AuRouteClocks(dev, au, TRUE, TRUE);
        HfpResult(dev,route,3,au->BtClocks,status);
        if (!NT_SUCCESS(status)) return status;
        PHYSICAL_ADDRESS address;
        address.QuadPart = 0x07773000;
        au->BtPins = MmMapIoSpaceEx(address, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
        if (!au->BtPins) return STATUS_INSUFFICIENT_RESOURCES;
        for (ULONG i = 0; i < 2; i++) {
            au->BtSavedPins[i] = SiaRead32(au->BtPins, i * 0x1000);
            SiaWrite32(au->BtPins, i * 0x1000, (au->BtSavedPins[i] & ~0x1bffu) | (i ? 0x80e : 0x80c));
        }
        ULONG version = SiaRead32(dev->BtBus, 0);
        if ((version >> 24) != 2) {
            HfpResult(dev,route,4,version,STATUS_DEVICE_CONFIGURATION_ERROR);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
        SiaWrite32(dev->BtBus, 0x5004, 0);
        KeInitializeDpc(&dev->BtDpc, BtDpc, dev);
        KeInitializeEvent(&dev->BtEvent, SynchronizationEvent, FALSE);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR irq = &dev->BtIrq;
        status = IoConnectInterrupt(&au->BtInterrupt, BtIsr, dev, NULL, irq->u.Interrupt.Vector,
            (KIRQL)irq->u.Interrupt.Level, (KIRQL)irq->u.Interrupt.Level, LevelSensitive, FALSE, irq->u.Interrupt.Affinity, FALSE);
        HfpResult(dev,route,5,irq->u.Interrupt.Vector,status);
        if (!NT_SUCCESS(status)) return status;
        SiaWrite32(dev->BtBus, 8, 1);
        SiaSleep(1);
        SiaWrite32(dev->BtBus, 0x1044, 1);
        SiaWrite32(dev->BtBus, 0x101c, 0x2f0018);
        SiaWrite32(dev->BtBus, 0x500, 1);
        SiaWrite32(dev->BtBus, 0x1048, 0x3bfff00);
        SiaWrite32(dev->BtBus, 0x314, 3);
        SiaWrite32(dev->BtBus, 0x18, 1);
        SiaWrite32(dev->BtBus, 0x714, 1);
        SiaWrite32(dev->BtBus, 4, 2);
        SiaWrite32(dev->BtBus, 0x5008, MAXULONG);
        SiaWrite32(dev->BtBus, 0x5008, 0);
        SiaWrite32(dev->BtBus, 0x5004, BT_IRQ_MASK);
        SiaWrite32(dev->BtBus, 4, 3);
        SiaWrite32(dev->BtBus, 0x5060, 1);
        SiaWrite32(dev->BtBus, 0x314, 0x80000003);
        status = BtWait(dev, 0x1090, 4, 4);
        if (NT_SUCCESS(status)) status = BtWrite(dev, au, 1, 0x40, 0xff);
        if (NT_SUCCESS(status)) status = BtWrite(dev, au, 1, 0x41, 4);
        if (NT_SUCCESS(status)) status = BtWrite(dev, au, 15, 0xf0, 1);
        HfpResult(dev,route,6,SiaRead32(dev->BtBus,0x1090),status);
        if (!NT_SUCCESS(status)) return status;
    }
    au->BtPorts |= 1u << route;
    status = BtPorts(dev, au);
    HfpResult(dev,route,7,SiaRead32(dev->BtBus,0x104c),status);
    return status;
}

static VOID BtStopPort(PSIA_DEVICE dev, PSIA_AUDIO au, ULONG route)
{
    if (au->BtPorts & (1u << route)) {
        au->BtPorts &= ~(1u << route);
        BtPorts(dev, au);
    }
    if (au->BtPorts) return;
    if (au->BtInterrupt) {
        SiaWrite32(dev->BtBus, 0x5004, 0);
        IoDisconnectInterrupt(au->BtInterrupt);
        KeFlushQueuedDpcs();
        au->BtInterrupt = NULL;
        SiaWrite32(dev->BtBus, 4, 0);
    }
    if (au->BtPins) {
        for (ULONG i = 0; i < 2; i++) SiaWrite32(au->BtPins, i * 0x1000, au->BtSavedPins[i]);
        MmUnmapIoSpace(au->BtPins, 0x2000);
        au->BtPins = NULL;
    }
    AuRouteClocks(dev, au, FALSE, TRUE);
    SiaHfpClose(dev);
}
