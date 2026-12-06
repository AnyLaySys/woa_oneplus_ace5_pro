static const UCHAR WcdRegisters[]={3,4,0x15,0x19};
static UCHAR WcdSaved[ARRAYSIZE(WcdRegisters)];
static UCHAR WcdPage;
static BOOLEAN WcdTouched,WcdPageTouched;

static BOOLEAN QchWcdEnd(VOID)
{
    ULONG Value;
    BOOLEAN Ok=!WcdPageTouched || (ScWriteWire(0,WcdPage) && ScReadWire(0,&Value) && Value==WcdPage);
    if(Ok)WcdPageTouched=FALSE;
    BOOLEAN Restored=ScEnd();return Ok && Restored;
}

static BOOLEAN QchWcdBegin(VOID)
{
    if(!ScBusBegin(1))return FALSE;
    ULONG Value;
    if(!WcdPageTouched){
        if(!ScReadWire(0,&Value)){ScEnd();return FALSE;}
        WcdPage=(UCHAR)Value;WcdPageTouched=TRUE;
    }
    if(ScWriteWire(0,4) && ScReadWire(0,&Value) && Value==4)return TRUE;
    QchWcdEnd();return FALSE;
}

static BOOLEAN QchWcdStop(VOID)
{
    if(!WcdTouched){
        if(!WcdPageTouched)return TRUE;
        return ScBusBegin(1) && QchWcdEnd();
    }
    if(!QchWcdBegin())return FALSE;
    ULONG Value;
    BOOLEAN Ok=ScReadWire(3,&Value) && ScWriteWire(3,(UCHAR)(Value&~0x18u));
    for(ULONG I=1;Ok && I<ARRAYSIZE(WcdRegisters);I++)Ok=ScWriteWire(WcdRegisters[I],WcdSaved[I]);
    if(Ok)Ok=ScWriteWire(3,WcdSaved[0]);
    for(ULONG I=0;Ok && I<ARRAYSIZE(WcdRegisters);I++)Ok=ScReadWire(WcdRegisters[I],&Value) && Value==WcdSaved[I];
    BOOLEAN Restored=QchWcdEnd();
    if(Ok && Restored)WcdTouched=FALSE;
    return Ok && Restored;
}

static BOOLEAN QchWcdStart(VOID)
{
    if(WcdTouched || WcdPageTouched || !QchWcdBegin())return FALSE;
    BOOLEAN Ok=TRUE;ULONG Value;
    for(ULONG I=0;Ok && I<ARRAYSIZE(WcdRegisters);I++){
        Ok=ScReadWire(WcdRegisters[I],&Value);if(Ok)WcdSaved[I]=(UCHAR)Value;
    }
    if(Ok)Ok=(WcdSaved[0]&0x87)==0x80 && (WcdSaved[1]&0x3c)==0x14 &&
        (WcdSaved[3]&7)==5 && ScReadWire(0x13,&Value) && (Value&3)==1;
    if(Ok){
        WcdTouched=TRUE;
        Ok=ScWriteWire(3,WcdSaved[0]&~0x18u) && ScWriteWire(0x19,WcdSaved[3]&~0x10u) &&
            ScWriteWire(0x15,WcdSaved[2]&~0x80u) && ScWriteWire(4,(WcdSaved[1]&~0x3cu)|0x28) &&
            ScWriteWire(3,WcdSaved[0]|0x18);
        if(Ok)Ok=ScReadWire(4,&Value) && (Value&0x3c)==0x28 &&
            ScReadWire(3,&Value) && (Value&0x98)==0x98;
    }
    BOOLEAN Restored=QchWcdEnd();return Ok && Restored;
}
