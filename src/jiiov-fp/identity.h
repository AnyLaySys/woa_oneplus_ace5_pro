#pragma once
typedef NTSTATUS (*JFP_EXCHANGE)(void *target, const UCHAR command[4], UCHAR rx[4]);

static NTSTATUS ReadIdentity(void *target, JFP_EXCHANGE exchange, ULONG *id) {
    static const UCHAR commands[][4] = {
        {0x08, 0, 0, 0}, {0x13, 0xfd, 0, 0}, {0x13, 0x20, 0, 0},
        {0x13, 0x6f, 0x10, 0}, {0x15, 2, 0, 0}, {0x15, 3, 0, 0}
    };
    ULONG value = 0;
    *id = 0;
    for (ULONG i = 0; i < 6; ++i) {
        UCHAR rx[4] = {0};
        NTSTATUS status = exchange(target, commands[i], rx);
        if (!NT_SUCCESS(status)) return status;
        if (i == 0 || i == 2) DelaySixMs();
        if (i >= 4) value |= (ULONG)rx[3] << (8 * (i - 4));
    }
    *id = value;
    return value == 0x5446 ? STATUS_SUCCESS : STATUS_DEVICE_PROTOCOL_ERROR;
}
