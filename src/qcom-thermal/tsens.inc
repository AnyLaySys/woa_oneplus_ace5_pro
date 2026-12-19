typedef struct {
    PULONG Base;
    WDFINTERRUPT Interrupt;
    ULONG Mask,Enable,Trips[16];
    ULONG Count;
} TSENS_BANK;

static ULONG TripBits(TSENS_BANK *b) {
    ULONG bits=(1u<<b->Count)-1;
    return bits|(bits<<16);
}

static VOID ClearTrips(TSENS_BANK *b,ULONG bits) {
    WRITE_REGISTER_ULONG(b->Base+3,bits);
    WRITE_REGISTER_ULONG(b->Base+3,0);
}

static VOID SaveTrips(TSENS_BANK *b) {
    PULONG base=b->Base;
    b->Mask=READ_REGISTER_ULONG(base+4);
    b->Enable=READ_REGISTER_ULONG(base+1);
    WRITE_REGISTER_ULONG(base+4,b->Mask|TripBits(b));
    for(ULONG i=0;i<b->Count;i++)b->Trips[i]=READ_REGISTER_ULONG(base+8+i);
}

static VOID RestoreTrips(TSENS_BANK *b) {
    PULONG base=b->Base;
    WRITE_REGISTER_ULONG(base+4,b->Mask|TripBits(b));
    for(ULONG i=0;i<b->Count;i++)WRITE_REGISTER_ULONG(base+8+i,b->Trips[i]);
    ClearTrips(b,TripBits(b));
    WRITE_REGISTER_ULONG(base+1,b->Enable);
    WRITE_REGISTER_ULONG(base+4,b->Mask);
}

static BOOLEAN TripInterrupt(TSENS_BANK *b) {
    ULONG mask=READ_REGISTER_ULONG(b->Base+4);
    if(!(READ_REGISTER_ULONG(b->Base+2)&~mask&TripBits(b)))return FALSE;
    WRITE_REGISTER_ULONG(b->Base+4,mask|TripBits(b));
    ClearTrips(b,TripBits(b));
    return TRUE;
}

static VOID ArmTrips(TSENS_BANK *b,const LONG *values) {
    PULONG base=b->Base;
    ULONG armed=0;
    WdfInterruptAcquireLock(b->Interrupt);
    WRITE_REGISTER_ULONG(base+4,b->Mask|TripBits(b));
    for(ULONG i=0;i<b->Count;i++) {
        if(values[i]==MINLONG)continue;
        LONG t=values[i]/100;
        LONG high=min(t+30,2040),low=max(t-30,-400);
        if(b->Count==16&&i>=1&&i<=8) {
            if(t<1100)high=min(high,1100);
            if(t>1090)low=max(low,1090);
        }
        ULONG trip=(b->Trips[i]&0xff000000u)|((high&0xfff)<<12)|(low&0xfff);
        WRITE_REGISTER_ULONG(base+8+i,trip);
        if(t>low)armed|=1u<<i;
        if(t<high)armed|=1u<<(i+16);
    }
    ClearTrips(b,TripBits(b));
    WRITE_REGISTER_ULONG(base+1,b->Enable|3);
    WRITE_REGISTER_ULONG(base+4,(b->Mask|TripBits(b))&~armed);
    WdfInterruptReleaseLock(b->Interrupt);
}
