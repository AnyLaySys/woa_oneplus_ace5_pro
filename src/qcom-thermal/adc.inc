static const USHORT AdcChannels[]={
    0x144,0x145,0x146,0x147,0x148,0x14a,0x14b,0x044,0x744,0x747,0x74b,0x74d,
    0x74a,0x75e,0x003,0x103,0x303,0x503,0x603,0x703,0x803,0x903,0x718,0x710
};

static LONG AdcTemperature(ULONG channel,ULONG code) {
    static const LONG Ntc[]={
        4250657,3962085,3694875,3447322,3217867,3005082,2807660,2624405,2454218,2296094,2149108,2012414,1885232,1766846,
        1656598,1553884,1458147,1368873,1285590,1207863,1135290,1067501,1004155,944935,889550,837731,789229,743813,
        701271,661405,624032,588982,556100,525239,496264,469050,443480,419448,396851,375597,355598,336775,
        319052,302359,286630,271806,257829,244646,232209,220471,209390,198926,189040,179698,170868,162519,
        154622,147150,140079,133385,127046,121042,115352,109960,104848,100000,95402,91038,86897,82965,
        79232,75686,72316,69114,66070,63176,60423,57804,55312,52940,50681,48531,46482,44530,
        42670,40897,39207,37595,36057,34590,33190,31853,30577,29358,28194,27082,26020,25004,
        24033,23104,22216,21367,20554,19776,19031,18318,17636,16982,16355,15755,15180,14628,
        14099,13592,13106,12640,12192,11762,11350,10954,10574,10209,9858,9521,9197,8886,
        8587,8299,8023,7757,7501,7254,7017,6789,6570,6358,6155,5959,5770,5588,
        5412,5243,5080,4923,4771,4625,4484,4348,4217,4090,3968,3850,3736,3626,
        3519,3417,3317,3221,3129,3039,2952,2868,2787,2709,2633,2560,2489,2420
    };
    static const USHORT Usb[]={
        46,47,49,50,52,53,55,56,58,60,61,63,65,67,
        69,71,73,75,78,80,82,85,87,90,93,96,99,102,
        105,108,112,115,119,123,126,131,135,139,143,148,153,158,
        163,168,174,179,185,191,197,204,210,217,224,232,239,247,
        255,264,272,281,290,300,310,320,330,341,352,363,375,387,
        400,412,426,439,453,467,482,497,512,528,544,561,578,595,
        613,631,649,668,687,706,726,746,766,787,808,829,850,872,
        893,915,938,960,982,1004,1027,1049,1072,1094,1117,1139,1161,1183,
        1205,1227,1248,1270,1291,1311,1332,1352,1372,1391,1410,1429,1447,1465,
        1482,1499,1515,1531,1547,1562,1577,1591,1605,1618,1631,1643,1655,1666,
        1677,1687,1697,1707,1716,1725
    };
    static const LONG Die[]={433700,473100,512400,551500,590500,629300,667900,706400,744600,782500,820100,857300};
    if(channel==0x74a||channel==0x75e) {
        ULONG mv=code*1875/0x70e4;
        if(mv>=Usb[0])
            for(ULONG i=0;i<RTL_NUMBER_OF(Usb);i++)if(mv<=Usb[i])return 125000-(LONG)i*1000;
        return MINLONG;
    }
    if(channel&0x40) {
        ULONG full=channel>>8==7?65535:16384;
        if(code>=full)return MINLONG;
        LONGLONG r=100000LL*code/(full-code);
        if(r<=Ntc[0])for(ULONG i=1;i<RTL_NUMBER_OF(Ntc);i++)if(r>=Ntc[i])
            return ((LONG)i-41)*1000+(LONG)((Ntc[i-1]-r)*1000/(Ntc[i-1]-Ntc[i]));
        return MINLONG;
    }
    if(code>0x7fff)return MINLONG;
    LONG uv=(LONG)(1875000LL*code/0x70e4);
    if(channel==0x710) {
        LONG t=(LONG)(30303LL*uv/100000)-277120;
        return t>=0&&t<=160000?t:MINLONG;
    }
    if(uv>=Die[0])for(ULONG i=1;i<RTL_NUMBER_OF(Die);i++)if(uv<=Die[i])
        return ((LONG)i-4)*20000+(uv-Die[i-1])*20000/(Die[i]-Die[i-1]);
    return MINLONG;
}

typedef struct {
    PULONG Read,Write,Irq;
    WDFINTERRUPT Interrupt;
    KEVENT Complete;
    UCHAR Saved[5],Owned;
    BOOLEAN Enabled,Configured;
} ADC_PORT;

static PULONG ThermalMap(ULONG address,ULONG size,ULONG access) {
    PHYSICAL_ADDRESS pa;pa.QuadPart=address;
    return MmMapIoSpaceEx(pa,size,access|PAGE_NOCACHE);
}

static VOID AdcClose(ADC_PORT *p) {
    if(p->Irq&&p->Irq!=p->Write)MmUnmapIoSpace(p->Irq,PAGE_SIZE);
    if(p->Write)MmUnmapIoSpace(p->Write,PAGE_SIZE);
    if(p->Read)MmUnmapIoSpace(p->Read,32);
    RtlZeroMemory(p,sizeof(*p));
}

static BOOLEAN AdcOpen(ADC_PORT *p,PULONG bus,ULONG count,ULONG id) {
    ULONG channel=MAXULONG,irq=MAXULONG;
    for(ULONG i=0;i<count;i++) {
        ULONG entry=READ_REGISTER_ULONG(bus+0x800+i);
        if(((entry>>8)&0xfff)!=id)continue;
        ULONG owner=READ_REGISTER_ULONG(bus+0xb400+i)&7;
        if(!owner)channel=i;
        if(entry&0x1000000)irq=owner?MAXULONG:i;
    }
    if(channel==MAXULONG)return FALSE;
    p->Read=ThermalMap(0x0c440000+channel*32,32,PAGE_READWRITE);
    p->Write=ThermalMap(0x0c500000+channel*4096,PAGE_SIZE,PAGE_READWRITE);
    if(!p->Read||!p->Write){AdcClose(p);return FALSE;}
    if(irq!=MAXULONG)p->Irq=irq==channel?p->Write:ThermalMap(0x0c500000+irq*4096,PAGE_SIZE,PAGE_READWRITE);
    KeInitializeEvent(&p->Complete,SynchronizationEvent,FALSE);
    return TRUE;
}

static BOOLEAN Transfer(ADC_PORT *p,ULONG reg,UCHAR *data,ULONG length,BOOLEAN write) {
    PULONG port=write?p->Write:p->Read;
    ULONG words[2]={0};
    if(write) {
        RtlCopyMemory(words,data,length);
        WRITE_REGISTER_ULONG(port+4,words[0]);
        if(length>4)WRITE_REGISTER_ULONG(port+5,words[1]);
    }
    WRITE_REGISTER_ULONG(port,(write?0:0x08000000)|(reg<<4)|(length-1));
    for(ULONG i=0;i<1000;i++) {
        ULONG status=READ_REGISTER_ULONG(port+2);
        if(status&14)return FALSE;
        if(status&1) {
            if(!write) {
                words[0]=READ_REGISTER_ULONG(port+6);
                if(length>4)words[1]=READ_REGISTER_ULONG(port+7);
                RtlCopyMemory(data,words,length);
            }
            return TRUE;
        }
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static BOOLEAN AdcTransfer(ADC_PORT *p,ULONG reg,UCHAR *data,ULONG length,BOOLEAN write) {
    if(p->Interrupt)WdfInterruptAcquireLock(p->Interrupt);
    BOOLEAN ok=Transfer(p,reg,data,length,write);
    if(p->Interrupt)WdfInterruptReleaseLock(p->Interrupt);
    return ok;
}

static BOOLEAN AdcWrite(ADC_PORT *p,ULONG reg,UCHAR value) {
    return AdcTransfer(p,reg,&value,1,TRUE);
}

static BOOLEAN AdcReady(ADC_PORT *p) {
    LARGE_INTEGER delay;delay.QuadPart=-10000;
    ULONGLONG end=KeQueryInterruptTime()+2000000;
    do {
        UCHAR state,request;
        if(!AdcTransfer(p,0x45,&state,1,FALSE))return FALSE;
        if(state==1) {
            if(!AdcTransfer(p,0xe5,&request,1,FALSE))return FALSE;
            if(!request)return TRUE;
        }
        KeDelayExecutionThread(KernelMode,FALSE,&delay);
    } while(KeQueryInterruptTime()<end);
    return FALSE;
}

static BOOLEAN AdcCommit(ADC_PORT *p,UCHAR channel) {
    return AdcWrite(p,0x50,channel)&&AdcWrite(p,0xe5,1)&&AdcReady(p);
}

static BOOLEAN AdcClear(ADC_PORT *p) {
    UCHAR eoc,error;
    if(!AdcTransfer(p,0x4a,&eoc,1,FALSE)||!AdcTransfer(p,0x6e,&error,1,FALSE))return FALSE;
    if(!((eoc|error)&1))return TRUE;
    if((error&1)&&!AdcWrite(p,0x4e,1))return FALSE;
    if((eoc&1)&&!AdcWrite(p,0x4b,1))return FALSE;
    return AdcCommit(p,0);
}

static BOOLEAN AdcConfig(ADC_PORT *p,ULONG ch,UCHAR slot,UCHAR timer) {
    UCHAR config[7];
    if(!AdcTransfer(p,0x4f,config,7,FALSE))return FALSE;
    config[0]=(UCHAR)(ch>>8);
    config[1]=0x80|slot;
    config[2]=timer;
    config[3]=(config[3]&0xc3)|((ch&0x40)&&ch!=0x74a&&ch!=0x75e?0x10:0x20)|(config[0]==7?4:8);
    config[4]=(config[4]&0x78)|0x80;
    config[5]=(UCHAR)ch;
    config[6]=(config[6]&0xf0)|(ch&0x40?2:0);
    return AdcTransfer(p,0x4f,config,7,TRUE);
}

static LONG AdcRead(ADC_PORT *p,ULONG index) {
    ULONG ch=AdcChannels[index];
    UCHAR state;
    if(!AdcReady(p)||!AdcClear(p)||!AdcConfig(p,ch,0,1))return MINLONG;
    KeClearEvent(&p->Complete);
    if(!AdcWrite(p,0xe5,1))return MINLONG;
    LARGE_INTEGER timeout;timeout.QuadPart=p->Enabled?-5000000:-10000;
    ULONGLONG end=KeQueryInterruptTime()+5000000;
    do {
        KeWaitForSingleObject(&p->Complete,Executive,KernelMode,FALSE,&timeout);
        if(!AdcTransfer(p,0x46,&state,1,FALSE))return MINLONG;
        if(state&0x81)break;
    } while(KeQueryInterruptTime()<end);
    USHORT code;
    LONG t=(state&0x81)==1&&AdcTransfer(p,0x5c,(UCHAR*)&code,2,FALSE)?AdcTemperature(ch,code):MINLONG;
    return AdcClear(p)?t:MINLONG;
}

static BOOLEAN AdcInterrupt(ADC_PORT *p,BOOLEAN *changed) {
    if(!p->Enabled||!(READ_REGISTER_ULONG(p->Irq+0x41)&2))return FALSE;
    WRITE_REGISTER_ULONG(p->Irq+0x42,2);
    UCHAR status[3],ack=2;
    if(!Transfer(p,0x14,&ack,1,TRUE)||!Transfer(p,0x48,status,3,FALSE)) {
        WRITE_REGISTER_ULONG(p->Irq+0x40,0);
        p->Enabled=FALSE;
        return TRUE;
    }
    if(status[2]&1)KeSetEvent(&p->Complete,IO_NO_INCREMENT,FALSE);
    if((status[0]|status[1])&p->Owned)*changed=TRUE;
    return TRUE;
}

static VOID AdcEnable(ADC_PORT *p) {
    if(!p->Irq||!AdcTransfer(p,0x11,p->Saved,5,FALSE)||(p->Saved[4]&2))return;
    p->Saved[3]=(UCHAR)(READ_REGISTER_ULONG(p->Irq+0x40)&1);
    UCHAR cfg[3]={p->Saved[0]|2,p->Saved[1]|2,p->Saved[2]&0xfd};
    if(!AdcTransfer(p,0x11,cfg,3,TRUE))return;
    p->Configured=p->Enabled=TRUE;
    WRITE_REGISTER_ULONG(p->Irq+0x42,2);
    WRITE_REGISTER_ULONG(p->Irq+0x40,1);
    if(!AdcWrite(p,0x14,2)||!AdcWrite(p,0x15,2)) {
        p->Configured=p->Enabled=FALSE;
        WRITE_REGISTER_ULONG(p->Irq+0x40,p->Saved[3]);
        AdcTransfer(p,0x11,p->Saved,3,TRUE);
    }
}

static VOID AdcDisable(ADC_PORT *p) {
    if(!p->Configured)return;
    AdcWrite(p,0x16,2);
    p->Configured=p->Enabled=FALSE;
    WRITE_REGISTER_ULONG(p->Irq+0x40,p->Saved[3]);
    for(UCHAR i=0;i<8;i++)if(p->Owned&(1u<<i)) {
        if(AdcReady(p)&&AdcWrite(p,0x51,0))AdcCommit(p,0x80|i);
    }
    p->Owned=0;
    AdcWrite(p,0x14,2);
    WRITE_REGISTER_ULONG(p->Irq+0x42,2);
    AdcTransfer(p,0x11,p->Saved,3,TRUE);
}

static USHORT AdcBound(ULONG ch,LONG target) {
    ULONG lo=0,hi=ch==0x74a||ch==0x75e?0x70e4:(ch>>8)==7?65535:16384;
    while(hi-lo>1) {
        ULONG mid=(lo+hi)/2;
        LONG temp=AdcTemperature(ch,mid);
        if(temp>=target||(temp==MINLONG&&mid<1024))lo=mid;
        else hi=mid;
    }
    return (USHORT)lo;
}

static const UCHAR Monitor[]={0,9,12,13,1,2,3,4,5,6,7,8,10,11};

static BOOLEAN AdcArm(ADC_PORT *p,UCHAR slot,ULONG index,LONG temp) {
    if(!p->Enabled||temp==MINLONG||!AdcReady(p))return FALSE;
    ULONG ch=AdcChannels[index];
    USHORT low=AdcBound(ch,temp+1000),high=AdcBound(ch,temp-1000);
    UCHAR limits[5]={3,(UCHAR)low,(UCHAR)(low>>8),(UCHAR)high,(UCHAR)(high>>8)};
    if(low>=high||!AdcConfig(p,ch,slot,4)||!AdcTransfer(p,0x56,limits,5,TRUE))return FALSE;
    if(!AdcWrite(p,0xe5,1)||!AdcReady(p))return FALSE;
    p->Owned|=(UCHAR)(1<<slot);
    return TRUE;
}

static VOID AdcStart(ADC_PORT *ports,LONG *values) {
    for(ULONG bank=0;bank<2;bank++) {
        ADC_PORT *p=ports+bank;
        UCHAR used;
        if(!p->Write||!AdcReady(p)||!AdcTransfer(p,0x47,&used,1,FALSE)||used)continue;
        AdcEnable(p);
        if(!p->Enabled)continue;
        for(UCHAR i=0;i<7;i++) {
            ULONG index=Monitor[bank*7+i];
            values[index]=AdcRead(ports,index);
            AdcArm(p,i+1,index,values[index]);
        }
    }
}

static ULONG AdcChanged(ADC_PORT *ports,LONG *values) {
    ULONG changes=0;
    for(ULONG bank=0;bank<2;bank++) {
        ADC_PORT *p=ports+bank;
        UCHAR status[2];
        if(!p->Owned||!AdcReady(p)||!AdcTransfer(p,0x48,status,2,FALSE))continue;
        status[0]&=p->Owned;
        status[1]&=p->Owned;
        UCHAR bits=status[0]|status[1];
        if(!bits||!AdcTransfer(p,0x4c,status,2,TRUE)||!AdcCommit(p,0))continue;
        for(UCHAR i=1;i<=7;i++)if(bits&(1<<i)) {
            ULONG index=Monitor[bank*7+i-1];
            USHORT code;
            if(!AdcTransfer(p,0x5c+2*i,(UCHAR*)&code,2,FALSE))continue;
            values[index]=AdcTemperature(AdcChannels[index],code);
            AdcArm(p,i,index,values[index]);
            changes|=1u<<index;
        }
    }
    return changes;
}
