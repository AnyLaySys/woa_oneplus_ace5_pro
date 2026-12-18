#pragma once
typedef struct {
    ULONG Status, Stage, Initial[3], Active[3], Final[3];
    ULONG Low, High, Reset, Restored, ReleaseStatus;
} JFP_PULSE;
#ifdef JFP_PULSE_IMPLEMENTATION

static NTSTATUS PulseLocked(JFP_L14B *rail, HRPMH *ctx, ULONG address,
                            PULONG gpio, JFP_PULSE *r, JFP_PAD_TRANSFER transfer, PVOID arg)
{
    r->Stage = 1;
    NTSTATUS status = RailReadWrite(ctx,address,FALSE,r->Initial);
    if (status != STATUS_SUCCESS) return status;
    if (r->Initial[0]!=3200 || r->Initial[1]!=7 || r->Initial[2] ||
        READ_REGISTER_ULONG(gpio)!=1 || READ_REGISTER_ULONG(gpio+1)!=0)
        return STATUS_DEVICE_BUSY;
    r->Stage = 2;
    WRITE_REGISTER_ULONG(gpio,0x200);
    PulseDelay(3);
    r->Low = READ_REGISTER_ULONG(gpio+1);
    status = STATUS_IO_DEVICE_ERROR;
    if (READ_REGISTER_ULONG(gpio)==0x200 && !r->Low) {
        r->Stage = 3;
        status = JfpRailLocked(rail,ctx,address,TRUE);
        if (status==STATUS_SUCCESS) {
            PulseDelay(30);
            r->Stage = 4;
            status = RailReadWrite(ctx,address,FALSE,r->Active);
            if (status==STATUS_SUCCESS) {
                status = STATUS_IO_DEVICE_ERROR;
                if (r->Active[0]==3200 && r->Active[1]==7 && r->Active[2]==1 &&
                    READ_REGISTER_ULONG(gpio)==0x200 && !READ_REGISTER_ULONG(gpio+1)) {
                    r->Stage = 5;
                    status = transfer(arg,gpio);
                }
            }
        }
    }
    if (READ_REGISTER_ULONG(gpio)==0x200) {
        WRITE_REGISTER_ULONG(gpio+1,0);
        PulseDelay(3);
    }
    r->Reset = READ_REGISTER_ULONG(gpio+1);
    if (r->Reset || READ_REGISTER_ULONG(gpio)!=0x200) status = STATUS_IO_DEVICE_ERROR;
    if (rail->Owned) {
        r->ReleaseStatus = (ULONG)JfpRailLocked(rail,ctx,address,FALSE);
        if (r->ReleaseStatus) return (NTSTATUS)r->ReleaseStatus;
        PulseDelay(30);
    }
    if (ctx->Faulted || rail->Faulted) return STATUS_IO_DEVICE_ERROR;
    NTSTATUS read = RailReadWrite(ctx,address,FALSE,r->Final);
    if (read!=STATUS_SUCCESS) return read;
    if (r->Final[0]!=3200 || r->Final[1]!=7 || r->Final[2] || r->Reset ||
        READ_REGISTER_ULONG(gpio)!=0x200) return STATUS_IO_DEVICE_ERROR;
    WRITE_REGISTER_ULONG(gpio,1);
    r->Restored = READ_REGISTER_ULONG(gpio);
    if (r->Restored!=1 || READ_REGISTER_ULONG(gpio+1)) return STATUS_IO_DEVICE_ERROR;
    if (status==STATUS_SUCCESS) r->Stage = 6;
    return status;
}
#endif
