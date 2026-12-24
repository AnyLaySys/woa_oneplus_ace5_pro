#include "adapter.h"
#include "aod-scene.h"
#include "../../ti-batt/power.h"
#define A830_BRIGHTNESS_DURATION_MS 180u
#define AOD_TRANSITION_TICKS 1800000ULL
#define AOD_FRAME_TICKS 300000ULL
#define A830_BRIGHTNESS_INTERVAL_MS 9u
#define A830_BRIGHTNESS_MAX_ADVANCE_MS 18u
static ULONG Read(PUCHAR base,ULONG offset) {return READ_REGISTER_ULONG((PULONG)(base+offset));}
static VOID Write(PUCHAR base,ULONG offset,ULONG value) {WRITE_REGISTER_ULONG((PULONG)(base+offset),value);}
static NTSTATUS Command(PUCHAR base,const ULONG *words,ULONG bytes) {
    static const ULONG offsets[]={0x11c,4,0x3c,0x84,0x100,0x104,0x110,0x15c,0x390,0x4c};
    ULONG saved[RTL_NUMBER_OF(offsets)];
    for(ULONG i=0;i<RTL_NUMBER_OF(offsets);i++)saved[i]=Read(base,offsets[i]);
    if(!(saved[1]&1) || saved[7] || !Read(base,0) || Read(base,0)==MAXULONG)return STATUS_DEVICE_NOT_READY;
    if(Read(base,8)&2)return STATUS_DEVICE_BUSY;
    Write(base,0x11c,saved[0]|0x200b3f);
    Write(base,4,saved[1]|5);
    Write(base,0x84,(saved[3]&~0xf000fu)|0x1004);
    Write(base,0x100,0);Write(base,0x104,0);
    Write(base,0x110,(saved[6]&0xaaaaaaa8u)|1);
    Write(base,0x15c,0x30006);
    for(ULONG i=0;i<bytes/4;i++)Write(base,0x17c,words[i]);
    if((bytes/4)&1)Write(base,0x17c,0);
    Write(base,0x3c,(saved[2]&0x00ffffffu)|0x10000000u);
    Write(base,0x390,saved[8]&~2u);Write(base,0x4c,bytes);
    Write(base,0x90,1);
    NTSTATUS status=STATUS_IO_TIMEOUT;
    LARGE_INTEGER pause;pause.QuadPart=-10000;
    for(ULONG i=0;i<200;i++) {
        if(Read(base,0x110)&1){status=STATUS_SUCCESS;break;}
        KeDelayExecutionThread(KernelMode,FALSE,&pause);
    }
    Write(base,0x15c,0);Write(base,0x1ec,1);KeStallExecutionProcessor(1);Write(base,0x1ec,0);
    Write(base,0x110,(saved[6]&0xaaaaaaaau)|1);
    for(ULONG i=RTL_NUMBER_OF(offsets);i--;)if(offsets[i]!=0x110)Write(base,offsets[i],saved[i]);
    return status;
}
static NTSTATUS Transfer(const ULONG *words,ULONG bytes) {
    PHYSICAL_ADDRESS address;address.QuadPart=0x0ae94000;
    PUCHAR base=MmMapIoSpaceEx(address,0x400,PAGE_READWRITE|PAGE_NOCACHE);
    if(!base)return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=Command(base,words,bytes);MmUnmapIoSpace(base,0x400);return status;
}
static NTSTATUS Send(UCHAR command,USHORT brightness) {
    ULONG words[]={command==0x51?0xc0390003u:0x80050000u|command,
        0xff000051u|((ULONG)(brightness>>8)<<8)|((ULONG)(brightness&255)<<16)};
    return Transfer(words,command==0x51?8:4);
}
static NTSTATUS Panel(A830_ADAPTER *a,BOOLEAN on) {
    if(a->PanelOn==on)return STATUS_SUCCESS;
    NTSTATUS status=Send(on?0x29:0x28,0);
    if(NT_SUCCESS(status)) {
        LARGE_INTEGER pause;pause.QuadPart=-200000;
        KeDelayExecutionThread(KernelMode,FALSE,&pause);a->PanelOn=on;
    }
    return status;
}
NTSTATUS A830PanelRefresh(ULONG hz) {
    if(hz!=60 && hz!=72 && hz!=90 && hz!=120)return STATUS_INVALID_PARAMETER;
    ULONG words[]={0x40390004,0x00a55aff,0x00150060|(hz==72?4u<<8:hz==90?2u<<8:0),
        0x40390004,0x02a55aff,0x40390005,0x000003c0,0,
        0x40390009,(hz==72?0x008300b0u:0x008000b0u),0x00000010,0,
        0x40390004,0x2da55aff,0x40390003,(hz==90?0x85u:0x83u)|(hz==60?1u<<8:0),
        0x001500f2|(hz==60?1u<<8:0),0xc0390004,0x00a55aff};
    return Transfer(words,sizeof(words));
}
NTSTATUS A830PanelMinRefresh(ULONG hz,ULONG step) {
    static const UCHAR normal[]={0x00,0x01,0x03,0x05,0x0b,0x77};
    static const UCHAR at90[]={0x00,0x01,0x02,0x05,0x08,0x59};
    C_ASSERT(RTL_NUMBER_OF(normal)==A830_LTPO_LAST_STEP+1);
    C_ASSERT(RTL_NUMBER_OF(at90)==A830_LTPO_LAST_STEP+1);
    if(step>A830_LTPO_LAST_STEP)return STATUS_INVALID_PARAMETER;
    if(hz==60 && !step)step=1;
    ULONG value=hz==90?0x85u|((ULONG)at90[step]<<8):0x83u|((ULONG)normal[step]<<8);
    const ULONG words[]={0x40390004,0x2da55aff,0x40390003,value,0xc0390004,0x00a55aff};
    return Transfer(words,sizeof(words));
}

static const UNICODE_STRING AodKey=RTL_CONSTANT_STRING(
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu\\Parameters");
static const UNICODE_STRING AodValue=RTL_CONSTANT_STRING(L"AodSettings");
static const UNICODE_STRING AodFontValue=RTL_CONSTANT_STRING(L"AodFont");

static BOOLEAN ValidAodSettings(const GPU_AOD_SETTINGS *settings) {
    return settings->Enabled<=1 && settings->Style<=2 && settings->Brightness>=1 &&
        settings->Brightness<=100 && settings->Date<=1 &&
        settings->Position<=GPU_AOD_LOWER && settings->Landscape<=1 && settings->Size>=30 && settings->Size<=180 &&
        settings->Battery<=1 && settings->Weekday<=1;
}

static NTSTATUS AodOpenKey(PHANDLE key,BOOLEAN write) {
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes,(PUNICODE_STRING)&AodKey,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE,NULL,NULL);
    return write?ZwCreateKey(key,KEY_SET_VALUE,&attributes,0,NULL,REG_OPTION_NON_VOLATILE,NULL):
        ZwOpenKey(key,KEY_QUERY_VALUE,&attributes);
}

static NTSTATUS AodRegistry(GPU_AOD_SETTINGS *settings,BOOLEAN write) {
    HANDLE key;
    NTSTATUS status=AodOpenKey(&key,write);
    if(!NT_SUCCESS(status))return status;
    if(write)status=ZwSetValueKey(key,(PUNICODE_STRING)&AodValue,0,REG_BINARY,settings,sizeof(*settings));
    else {
        ULONG buffer[(FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION,Data)+sizeof(*settings))/sizeof(ULONG)];
        PKEY_VALUE_PARTIAL_INFORMATION value=(PVOID)buffer;
        ULONG bytes;
        status=ZwQueryValueKey(key,(PUNICODE_STRING)&AodValue,KeyValuePartialInformation,value,sizeof(buffer),&bytes);
        if(NT_SUCCESS(status)) {
            GPU_AOD_SETTINGS stored={.Size=100,.Battery=1,.Weekday=1};
            if(value->Type!=REG_BINARY || !GpuAodSettingsBytes(value->DataLength))status=STATUS_DATA_ERROR;
            else {
                RtlCopyMemory(&stored,value->Data,value->DataLength);
                if(stored.Position==4)stored.Position=GPU_AOD_AUTO;
                if(ValidAodSettings(&stored))*settings=stored;
                else status=STATUS_DATA_ERROR;
            }
        }
    }
    ZwClose(key);
    return status;
}

static BOOLEAN ValidAodFont(const VOID *buffer,ULONG bytes) {
    if(bytes==sizeof(GPU_AOD_LEGACY_FONT))return TRUE;
    if(bytes<sizeof(GPU_AOD_FONT))return FALSE;
    const GPU_AOD_FONT *font=buffer;
    if(font->Size<30 || font->Size>180 || font->Style>2 ||
       font->Name[GPU_AOD_FONT_NAME_BYTES-2] || font->Name[GPU_AOD_FONT_NAME_BYTES-1])return FALSE;
    if(font->Version==GPU_AOD_FONT_VERSION)return AodSceneValid(buffer,bytes);
    return font->Version>=1 && font->Version<=3 && bytes==GpuAodGlyphOffset(font->Version==1?42:font->Version==2?34:GPU_AOD_GLYPH_COUNT,
            font->Size,font->Style,font->Version);
}

static NTSTATUS AodFontRegistry(A830_ADAPTER *a,const VOID *font,ULONG bytes,BOOLEAN write) {
    HANDLE key;
    NTSTATUS status=AodOpenKey(&key,write);
    if(!NT_SUCCESS(status))return status;
    PKEY_VALUE_PARTIAL_INFORMATION value=NULL;
    if(font || !write) {
        ULONG size=FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION,Data)+bytes;
        if(!write) {
            ULONG required;
            status=ZwQueryValueKey(key,(PUNICODE_STRING)&AodFontValue,KeyValuePartialInformation,NULL,0,&required);
            if(status!=STATUS_BUFFER_TOO_SMALL || required<(ULONG)FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION,Data) ||
               required>FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION,Data)+GPU_AOD_SCENE_MAX_BYTES) {
                ZwClose(key);
                return NT_SUCCESS(status)?STATUS_DATA_ERROR:status;
            }
            size=required;
        }
        value=ExAllocatePool2(POOL_FLAG_PAGED,size,GPU_TAG);
        if(!value)status=STATUS_INSUFFICIENT_RESOURCES;
        else if(write) {
            status=ZwSetValueKey(key,(PUNICODE_STRING)&AodFontValue,0,REG_BINARY,(PVOID)font,bytes);
            if(NT_SUCCESS(status)) {
                value->DataLength=bytes;
                RtlCopyMemory(value->Data,font,bytes);
            }
        } else {
            ULONG read;
            status=ZwQueryValueKey(key,(PUNICODE_STRING)&AodFontValue,KeyValuePartialInformation,value,size,&read);
            if(NT_SUCCESS(status) && (value->Type!=REG_BINARY || !ValidAodFont(value->Data,value->DataLength)))
                status=STATUS_DATA_ERROR;
        }
    } else {
        status=ZwDeleteValueKey(key,(PUNICODE_STRING)&AodFontValue);
        if(status==STATUS_OBJECT_NAME_NOT_FOUND)status=STATUS_SUCCESS;
    }
    ZwClose(key);
    if(NT_SUCCESS(status)) {
        if(a->AodFont)ExFreePoolWithTag(a->AodFont,GPU_TAG);
        a->AodFont=value;
    } else if(value)ExFreePoolWithTag(value,GPU_TAG);
    return status;
}

static VOID LoadAodSettings(A830_ADAPTER *a) {
    if(!a->AodSettings.Brightness) {
        a->AodSettings=(GPU_AOD_SETTINGS){.Brightness=1,.Date=1,.Size=100,.Battery=1,.Weekday=1};
        AodRegistry(&a->AodSettings,FALSE);
        AodFontRegistry(a,NULL,0,FALSE);
    }
}

NTSTATUS A830AodSettings(A830_ADAPTER *a,PVOID buffer,ULONG bytes,BOOLEAN write) {
    LockPanel(a);
    LoadAodSettings(a);
    NTSTATUS status=STATUS_SUCCESS;
    if(!write)RtlCopyMemory(buffer,&a->AodSettings,bytes);
    else {
        GPU_AOD_SETTINGS settings=a->AodSettings;
        RtlCopyMemory(&settings,buffer,bytes);
        if(!ValidAodSettings(&settings))status=STATUS_INVALID_PARAMETER;
        else if(!RtlEqualMemory(&settings,&a->AodSettings,sizeof(settings))) {
            status=AodRegistry(&settings,TRUE);
            if(NT_SUCCESS(status))a->AodSettings=settings;
        }
    }
    UnlockPanel(a);
    return status;
}

NTSTATUS A830AodFont(A830_ADAPTER *a,PVOID buffer,ULONG input,ULONG output) {
    if((output && input) || (input && !ValidAodFont(buffer,input)))
        return STATUS_INVALID_PARAMETER;
    LockPanel(a);
    LoadAodSettings(a);
    NTSTATUS status=STATUS_SUCCESS;
    if(output) {
        BOOLEAN legacy=a->AodFont && a->AodFont->DataLength==sizeof(GPU_AOD_LEGACY_FONT);
        const GPU_AOD_FONT *font=a->AodFont?(const VOID *)a->AodFont->Data:NULL;
        if(output==sizeof(GPU_AOD_FONT)) {
            GPU_AOD_FONT header={.Version=GPU_AOD_FONT_VERSION,.Size=a->AodSettings.Size,.Style=a->AodSettings.Style};
            if(font)RtlCopyMemory(header.Name,legacy?(const VOID *)font:font->Name,sizeof(header.Name));
            RtlCopyMemory(buffer,&header,sizeof(header));
        } else if(output==sizeof(GPU_AOD_LEGACY_FONT)) {
            if(legacy)RtlCopyMemory(buffer,font,output);
            else {
                GPU_AOD_LEGACY_FONT *old=buffer;
                RtlZeroMemory(old,output);
                if(font)RtlCopyMemory(old->Name,font->Name,sizeof(old->Name));
                if(font && font->Version<=3) {
                    for(ULONG glyph=0;glyph<12;glyph++) {
                        ULONG index=font->Version>=2 && glyph==11?22:glyph;
                        ULONG size=GpuAodGlyphSize(index,font->Size,font->Style,font->Version);
                        const UCHAR *samples=(const UCHAR *)font+GpuAodGlyphOffset(index,font->Size,font->Style,font->Version);
                        for(ULONG y=0;y<GPU_AOD_GLYPH_SIZE;y++)for(ULONG x=0;x<GPU_AOD_GLYPH_SIZE;x++)
                            old->Glyphs[glyph][y*GPU_AOD_GLYPH_SIZE+x]=samples[y*size/GPU_AOD_GLYPH_SIZE*size+x*size/GPU_AOD_GLYPH_SIZE];
                    }
                }
            }
        } else if(font && !legacy && output==a->AodFont->DataLength)RtlCopyMemory(buffer,font,output);
        else status=STATUS_INVALID_PARAMETER;
    } else if(input || a->AodFont)status=AodFontRegistry(a,input?buffer:NULL,input,TRUE);
    UnlockPanel(a);
    return status;
}

typedef struct {const UCHAR *Pixels;ULONG Source,Left,Width,Frame,Advance;} AOD_GLYPH;
typedef struct {ULONG Glyphs[8],Gaps[8],Count,Width;} AOD_TEXT;
static const ULONG AodDigits[]={0x1f8c63f,0x046108e,0x1f0fc1f,0x1f0fc3f,0x118fc21,
    0x1f87c3f,0x1f87e3f,0x1f08421,0x1f8fc21,0x1f8fc3f};

static BOOLEAN AodCustomFont(A830_ADAPTER *a) {
    if(!a->AodFont)return FALSE;
    const GPU_AOD_FONT *font=(const VOID *)a->AodFont->Data;
    const UCHAR *name=a->AodFont->DataLength==sizeof(GPU_AOD_LEGACY_FONT)?(const VOID *)font:font->Name;
    return name[0] || name[1];
}

static AOD_GLYPH AodResizeGlyph(AOD_GLYPH glyph,ULONG frame) {
    glyph.Frame=frame;
    glyph.Advance=(glyph.Width*frame+glyph.Source-1)/glyph.Source;
    return glyph;
}

static AOD_GLYPH AodMeasure(A830_ADAPTER *a,ULONG index) {
    AOD_GLYPH glyph={.Frame=GpuAodGlyphSize(index,a->AodSettings.Size,a->AodSettings.Style,GPU_AOD_FONT_VERSION)};
    if(!a->AodFont)return glyph;
    const GPU_AOD_FONT *font=(const VOID *)a->AodFont->Data;
    BOOLEAN legacy=a->AodFont->DataLength==sizeof(GPU_AOD_LEGACY_FONT);
    if(legacy) {
        if(index>=11 && index<=20)index-=11;
        else if(index==22)index=11;
        if(index>=12)return glyph;
        glyph.Source=GPU_AOD_GLYPH_SIZE;
        glyph.Pixels=((const GPU_AOD_LEGACY_FONT *)font)->Glyphs[index];
    } else {
        if(index==34 && font->Version<3)return glyph;
        if(font->Version==2 && index==33)
            glyph.Frame=GpuAodGlyphSize(index,a->AodSettings.Size,a->AodSettings.Style,2);
        if(font->Version==1 && index>=11) {
            static const UCHAR mapping[]={22,23,24,25,26,27,28,29,30,31,32,11,33,255,34,35,36,37,38,39,40,41,255};
            index=mapping[index-11];
            if(index==255)return glyph;
        }
        glyph.Source=GpuAodGlyphSize(index,font->Size,font->Style,font->Version);
        glyph.Pixels=(const UCHAR *)font+GpuAodGlyphOffset(index,font->Size,font->Style,font->Version);
    }
    ULONG left=glyph.Source,right=0;
    for(ULONG y=0;y<glyph.Source;y++)for(ULONG x=0;x<glyph.Source;x++) {
        if(glyph.Pixels[y*glyph.Source+x]){left=min(left,x);right=max(right,x+1);}
    }
    if(right<=left)return glyph;
    glyph.Left=left;
    glyph.Width=right-left;
    return AodResizeGlyph(glyph,glyph.Frame);
}

static VOID AodBlendGlyph(A830_ADAPTER *a,const AOD_GLYPH *glyph,ULONG x,ULONG y,
                          ULONG split,ULONG filled,ULONG empty) {
    if(!glyph->Advance)return;
    ULONG pitch=a->DisplayInfo.Pitch/sizeof(ULONG);
    BOOLEAN landscape=a->AodSettings.Landscape!=0;
    ULONG width=landscape?a->DisplayInfo.Height:a->DisplayInfo.Width;
    ULONG height=landscape?a->DisplayInfo.Width:a->DisplayInfo.Height;
    if(x>=width || y>=height)return;
    ULONG rows=min(glyph->Frame,height-y),columns=min(glyph->Advance,width-x);
    PULONG pixels=(PULONG)a->AodFrame->Cpu;
    if(landscape)pixels+=x*pitch+a->DisplayInfo.Width-y-1;
    else pixels+=y*pitch+x;
    for(ULONG row=0;row<rows;row++) {
        const UCHAR *scan=glyph->Pixels+(glyph->Source==glyph->Frame?row:row*glyph->Source/glyph->Frame)*glyph->Source+glyph->Left;
        PULONG line=landscape?pixels-row:pixels+row*pitch;
        for(ULONG col=0;col<columns;col++) {
            ULONG level=scan[glyph->Source==glyph->Frame?col:min(glyph->Width-1,col*glyph->Source/glyph->Frame)];
            if(!level)continue;
            PULONG pixel=&line[col*(landscape?pitch:1)];
            ULONG color=x+col<split?filled:empty;
            *pixel=AodComposite(*pixel,color,level);
        }
    }
}

static VOID AodGlyph(A830_ADAPTER *a,const AOD_GLYPH *glyph,ULONG x,ULONG y) {
    AodBlendGlyph(a,glyph,x,y,0,0,0xeeeeeeu);
}

static VOID AodRect(A830_ADAPTER *a,ULONG x,ULONG y,ULONG width,ULONG height) {
    ULONG panelWidth=a->AodSettings.Landscape?a->DisplayInfo.Height:a->DisplayInfo.Width;
    ULONG panelHeight=a->AodSettings.Landscape?a->DisplayInfo.Width:a->DisplayInfo.Height;
    if(x>=panelWidth || y>=panelHeight)return;
    width=min(width,panelWidth-x);height=min(height,panelHeight-y);
    if(a->AodSettings.Landscape) {
        ULONG left=a->DisplayInfo.Width-y-height;
        y=x;x=left;
        ULONG rows=width;width=height;height=rows;
    }
    for(ULONG row=0;row<height;row++)
        RtlFillMemoryUlong(a->AodFrame->Cpu+(y+row)*a->DisplayInfo.Pitch+x*4,width*4,0xffeeeeeeu);
}

static ULONG AodDigitLeft(ULONG value) {
    ULONG left=4;
    for(ULONG bit=0;bit<25;bit++)if(AodDigits[value]&(1u<<(24-bit)))left=min(left,bit%5);
    return left;
}

static ULONG AodDigitWidth(ULONG value,ULONG frame) {
    ULONG right=0;
    for(ULONG bit=0;bit<25;bit++)if(AodDigits[value]&(1u<<(24-bit)))right=max(right,bit%5+1);
    return (right-AodDigitLeft(value))*frame/5;
}

static VOID AodDigit(A830_ADAPTER *a,const AOD_GLYPH *glyphs,ULONG value,ULONG x,ULONG y,BOOLEAN custom) {
    if(custom){AodGlyph(a,&glyphs[value],x,y);return;}
    ULONG frame=glyphs[value].Frame,left=AodDigitLeft(value),ink=frame/5;
    if(a->AodSettings.Style==2)ink-=max(1u,ink/5);
    for(ULONG bit=0;bit<25;bit++)if(AodDigits[value]&(1u<<(24-bit)))
        AodRect(a,x+(bit%5-left)*frame/5,y+(bit/5)*frame/5,ink,ink);
}

static VOID AodAppend(AOD_TEXT *text,ULONG glyph,ULONG gap,const AOD_GLYPH *glyphs) {
    if(!glyphs[glyph].Advance)return;
    text->Gaps[text->Count]=text->Count?gap:0;
    text->Glyphs[text->Count++]=glyph;
    text->Width+=glyphs[glyph].Advance+(text->Count>1?gap:0);
}

static VOID AodNumber(AOD_TEXT *text,ULONG value,ULONG gap,ULONG firstGap,const AOD_GLYPH *glyphs) {
    for(ULONG divisor=value>=100?100:value>=10?10:1;divisor;divisor/=10) {
        AodAppend(text,11+value/divisor%10,firstGap,glyphs);
        firstGap=gap;
    }
}

static VOID AodBattery(A830_ADAPTER *a,const AOD_TEXT *number,const AOD_GLYPH *glyphs,
                       const AOD_GLYPH *state,ULONG x,ULONG y,ULONG frame,ULONG percent,BOOLEAN charging) {
    const AOD_GLYPH *body=&glyphs[33];
    ULONG split=x+body->Advance*percent/100;
    ULONG face=charging?0x91dbaau:percent<=20?0xffb4abu:0xf0f1f3u;
    AodBlendGlyph(a,body,x,y+frame/2-body->Frame/2,split,face,0x373b41u);
    AodBlendGlyph(a,state,x+body->Advance+body->Frame*6/220,y+frame/2-state->Frame/2,0,0,
        charging?face:0xffffffu);
    ULONG left=x+(body->Advance-number->Width)/2;
    for(ULONG i=0;i<number->Count;i++) {
        AOD_GLYPH digit=AodResizeGlyph(glyphs[number->Glyphs[i]],body->Frame*45/220);
        left+=number->Gaps[i];
        AodBlendGlyph(a,&digit,left,y+frame/2-digit.Frame/2,split,0x181c1eu,0xffffffu);
        left+=digit.Advance;
    }
}

static VOID AodText(A830_ADAPTER *a,const AOD_TEXT *text,const AOD_GLYPH *glyphs,ULONG x,ULONG y,ULONG frame,ULONG percent) {
    for(ULONG i=0;i<text->Count;i++) {
        ULONG index=text->Glyphs[i];const AOD_GLYPH *glyph=&glyphs[index];
        x+=text->Gaps[i];
        AodGlyph(a,glyph,x,(ULONG)((LONG)y+((LONG)frame-(LONG)glyph->Frame)/2));
        if(index==33 && percent) {
            ULONG width=glyph->Frame*3/4*percent/100,height=glyph->Frame*5/16;
            ULONG radius=min(height/5,width/2),left=x+glyph->Frame/8,top=y+(frame-height)/2;
            for(ULONG row=0;row<height;row++) {
                ULONG edge=min(row,height-row-1),inset=edge<radius?(radius-edge)*(radius-edge)/max(1u,radius):0;
                if(width>2*inset)AodRect(a,left+inset,top+row,width-2*inset,1);
            }
        }
        x+=glyph->Advance;
    }
}

static VOID AodLegacyDraw(A830_ADAPTER *a,const TIME_FIELDS *fields,ULONG zone,ULONG flags,ULONG percent,BOOLEAN charging) {
    const GPU_AOD_SETTINGS *settings=&a->AodSettings;
    BOOLEAN stacked=settings->Style==1,custom=AodCustomFont(a);
    ULONG width=settings->Landscape?a->DisplayInfo.Height:a->DisplayInfo.Width;
    ULONG height=settings->Landscape?a->DisplayInfo.Width:a->DisplayInfo.Height;
    AOD_GLYPH glyphs[GPU_AOD_GLYPH_COUNT];
    for(ULONG i=0;i<GPU_AOD_GLYPH_COUNT;i++)glyphs[i]=AodMeasure(a,i);
    ULONG frame=glyphs[0].Frame,info=glyphs[11].Frame;
    ULONG digits[]={fields->Hour/10,fields->Hour%10,fields->Minute/10,fields->Minute%10},advances[4],sum=0;
    for(ULONG i=0;i<4;i++){advances[i]=custom?glyphs[digits[i]].Advance:AodDigitWidth(digits[i],frame);sum+=advances[i];}
    ULONG colon=custom?glyphs[10].Advance:max(1u,frame*4/45),gap=frame*8/45;
    if(!stacked)gap=min(gap,width>sum+colon?(width-sum-colon)/6:0);
    ULONG clockWidth=stacked?max(advances[0]+advances[1],advances[2]+advances[3])+gap:sum+colon+6*gap;
    ULONG clockHeight=stacked?2*frame+frame*3/10:frame;
    ULONG infoTop=clockHeight+frame*4/5;
    AOD_TEXT rows[3]={0};ULONG charGap=max(1u,info/8),dateGap=max(1u,info*3/20);
    if(settings->Date) {
        AodNumber(&rows[0],fields->Month,dateGap,dateGap,glyphs);AodAppend(&rows[0],22,dateGap,glyphs);
        AodNumber(&rows[0],fields->Day,dateGap,dateGap,glyphs);AodAppend(&rows[0],31,dateGap,glyphs);
    }
    if(settings->Weekday) {
        AodAppend(&rows[1],23,charGap,glyphs);AodAppend(&rows[1],24,charGap,glyphs);
        AodAppend(&rows[1],25+(fields->Weekday+6)%7,charGap,glyphs);
    }
    ULONG batteryWidth=0;
    AOD_GLYPH batteryState={0};
    if((flags&(GPU_AOD_BATTERY|GPU_AOD_INVALID_BATTERY))==GPU_AOD_BATTERY) {
        if(glyphs[34].Advance && glyphs[33].Advance) {
            ULONG bodyFrame=glyphs[33].Frame;
            batteryState=AodResizeGlyph(glyphs[charging?32:34],bodyFrame*27/220);
            batteryWidth=glyphs[33].Advance+bodyFrame*6/220+batteryState.Advance;
            for(ULONG i=11;i<=20;i++)glyphs[i]=AodResizeGlyph(glyphs[i],bodyFrame*45/220);
            AodNumber(&rows[2],percent,max(1u,bodyFrame/70),0,glyphs);
            for(ULONG i=11;i<=20;i++)glyphs[i]=AodResizeGlyph(glyphs[i],info);
        } else {
            AodAppend(&rows[2],33,0,glyphs);
            AodNumber(&rows[2],percent,charGap,info/4,glyphs);
            AodAppend(&rows[2],21,charGap,glyphs);
            if(charging)AodAppend(&rows[2],32,info/4,glyphs);
        }
    }
    ULONG lineWidth=0,groups=0;
    for(ULONG i=0;i<3;i++)if(rows[i].Count){lineWidth+=(i==2 && batteryWidth)?batteryWidth:rows[i].Width;groups++;}
    ULONG groupGap=info*3/4;
    if(groups>1){groupGap=min(groupGap,width>lineWidth?(width-lineWidth)/(groups-1):0);lineWidth+=(groups-1)*groupGap;}
    clockWidth=max(clockWidth,lineWidth);
    ULONG totalHeight=groups?infoTop+info:clockHeight;
    ULONG freeX=width>clockWidth?width-clockWidth:0,freeY=height>totalHeight?height-totalHeight:0;
    ULONG x=freeX/2;
    ULONG anchor=zone==0?height/3:zone==1?height/2:height*2/3;
    ULONG y=anchor>totalHeight/2?min(anchor-totalHeight/2,freeY):0;
    RtlFillMemoryUlong(a->AodFrame->Cpu,a->AodFrame->Size,0xff000000u);
    if(stacked) {
        for(ULONG i=0;i<2;i++) {
            ULONG left=x+(clockWidth-advances[2*i]-advances[2*i+1]-gap)/2,top=y+i*(frame+frame*3/10);
            AodDigit(a,glyphs,digits[2*i],left,top,custom);
            AodDigit(a,glyphs,digits[2*i+1],left+advances[2*i]+gap,top,custom);
        }
    } else {
        ULONG left=x+(clockWidth-sum-colon-6*gap)/2;
        AodDigit(a,glyphs,digits[0],left,y,custom);left+=advances[0]+gap;
        AodDigit(a,glyphs,digits[1],left,y,custom);left+=advances[1]+2*gap;
        if(custom)AodGlyph(a,&glyphs[10],left,y+(frame-glyphs[10].Frame)/2);
        else {AodRect(a,left,y+frame/5,colon,colon);AodRect(a,left,y+frame*3/5,colon,colon);}
        left+=colon+2*gap;AodDigit(a,glyphs,digits[2],left,y,custom);
        AodDigit(a,glyphs,digits[3],left+advances[2]+gap,y,custom);
    }
    ULONG left=x+(clockWidth-lineWidth)/2;
    for(ULONG i=0;i<3;i++)if(rows[i].Count) {
        if(i==2 && batteryWidth)AodBattery(a,&rows[i],glyphs,&batteryState,left,y+infoTop,info,percent,charging);
        else AodText(a,&rows[i],glyphs,left,y+infoTop,info,percent);
        left+=rows[i].Width+groupGap;
    }
}

static VOID AodDraw(A830_ADAPTER *a,ULONG battery,ULONG previous,ULONG progress) {
    LARGE_INTEGER time,local;TIME_FIELDS fields;
    KeQuerySystemTimePrecise(&time);ExSystemTimeToLocalTime(&time,&local);RtlTimeToTimeFields(&local,&fields);
    const GPU_AOD_SETTINGS *settings=&a->AodSettings;
    if(!a->AodActive)a->AodStartMinute=(UCHAR)fields.Minute;
    ULONG zone=settings->Position==GPU_AOD_AUTO?(fields.Minute+60-a->AodStartMinute)%3:
        settings->Position==GPU_AOD_UPPER?0:settings->Position==GPU_AOD_CENTER?1:2;
    ULONG flags=(settings->Date?GPU_AOD_DATE:0)|(settings->Weekday?GPU_AOD_WEEKDAY:0);
    ULONG percent=battery&QCB_DISPLAY_LEVEL;
    BOOLEAN charging=(battery&QCB_DISPLAY_CHARGING)!=0;
    if(settings->Battery) {
        flags|=GPU_AOD_BATTERY;
        if(battery&QCB_DISPLAY_VALID)
            flags|=(charging?GPU_AOD_CHARGING:0)|(percent<=20?GPU_AOD_LOW:0)|
                (ReadAcquire(&a->AodEnergySaver)?GPU_AOD_SAVER:0);
        else flags|=GPU_AOD_INVALID_BATTERY;
    }
    ULONG oldFlags=flags&~GPU_AOD_CHARGING;
    if((flags&GPU_AOD_BATTERY) && (previous&QCB_DISPLAY_CHARGING))oldFlags|=GPU_AOD_CHARGING;
    if(a->AodFont && a->AodFont->DataLength!=sizeof(GPU_AOD_LEGACY_FONT) &&
       ((const GPU_AOD_FONT *)a->AodFont->Data)->Version==GPU_AOD_FONT_VERSION) {
        ULONG values[]={0,fields.Hour,fields.Minute,fields.Month,fields.Day,(fields.Weekday+6)%7,percent};
        AodSceneDraw(a,a->AodFont->Data,zone,flags,values,oldFlags,progress);
    } else AodLegacyDraw(a,&fields,zone,flags,percent,charging);
    KeMemoryBarrier();
    a->AodDue=KeQueryInterruptTime()+(60000-fields.Second*1000-fields.Milliseconds)*10000ULL;
}

static NTSTATUS Adjust(A830_ADAPTER *a,BOOLEAN off);

static NTSTATUS AodLeave(A830_ADAPTER *a,BOOLEAN fade) {
    NTSTATUS status=A830DpuResume(a);
    if(NT_SUCCESS(status) && fade)status=Adjust(a,TRUE);
    if(NT_SUCCESS(status))status=A830DpuAodFrame(a,0);
    if(NT_SUCCESS(status)) {
        a->AodActive=FALSE;
        a->AodDue=a->AodTransitionStart=0;
    }
    return status;
}

static NTSTATUS AodEnter(A830_ADAPTER *a) {
    if(!a->Dpu || a->DisplayInfo.Width<808 || a->DisplayInfo.Height<1000)
        return STATUS_NOT_SUPPORTED;
    if(!a->AodBuffers[0].Mdl) {
        NTSTATUS status=GpuAllocateContiguous(&a->AodBuffers[0],(ULONG)a->FramebufferSize,MmWriteCombined,MAXULONG,0);
        if(!NT_SUCCESS(status))return status;
    }
    if(!a->AodBuffers[1].Mdl)
        GpuAllocateContiguous(&a->AodBuffers[1],(ULONG)a->FramebufferSize,MmWriteCombined,MAXULONG,0);
    a->AodFrame=A830DpuAodBackBuffer(a);
    if(!a->AodFrame)return STATUS_DEVICE_BUSY;
    NTSTATUS status=Adjust(a,TRUE);
    if(!NT_SUCCESS(status))return status;
    a->AodTransitionStart=0;
    a->AodShownBattery=(ULONG)ReadAcquire(&a->AodBatteryState);
    AodDraw(a,a->AodShownBattery,a->AodShownBattery,255);
    status=A830DpuAodFrame(a,a->AodFrame->Physical);
    if(NT_SUCCESS(status)) {
        a->AodActive=TRUE;
        return STATUS_SUCCESS;
    }
    A830DpuAodFrame(a,0);
    a->AodDue=0;
    return status;
}

static VOID QueueFade(A830_ADAPTER *a);
static BOOLEAN HbmSafe(A830_ADAPTER *a,ULONGLONG now) {
    ULONGLONG sample=(ULONGLONG)ReadAcquire64(&a->BatterySample);
    return now/10000-(sample>>16)<=QCB_POWER_MAX_AGE_MS && (USHORT)sample>=2332 &&
        (USHORT)sample*10<=27315+4500 && HbmThermalReady(&a->Hardware);
}
static ULONGLONG HbmUpdate(A830_ADAPTER *a) {
    ULONGLONG now=KeQueryInterruptTime();
    BOOLEAN active=a->Brightness==100 && a->HdrEnabled && !a->AodActive && a->PanelOn &&
        a->MonitorOn && a->AdapterOn && !a->Stopping && !a->DisplayBlanked && !a->DisplayOverrides;
    if(active && now<a->HbmCheck)return a->HbmCheck;
    ULONG battery=ReadAcquire(&a->AodBatteryState);
    active=active && (!a->HbmUntil || now<a->HbmUntil) && !a->AodEnergySaver &&
        (battery&QCB_DISPLAY_VALID) && (battery&QCB_DISPLAY_LEVEL)>20 && HbmSafe(a,now);
    if(active && !a->HbmUntil)a->HbmUntil=now+90000000ULL;
    if(!active && a->HbmCheck)a->HbmUntil=now;
    a->HbmCheck=active?min(a->HbmUntil,now+5000000ULL):0;
    QueueFade(a);
    return a->HbmCheck;
}
ULONGLONG A830PanelUpdate(A830_ADAPTER *a) {
    if(!a->AodActive && !a->HbmCheck && a->PanelBrightness<=0xDBB &&
       (a->Brightness!=100 || !a->HdrEnabled || a->HbmUntil))return 0;
    LockPanel(a);
    ULONGLONG due=HbmUpdate(a);
    if(a->AodActive && !a->Stopping) {
        ULONGLONG now=KeQueryInterruptTime();
        ULONG battery=(ULONG)ReadAcquire(&a->AodBatteryState);
        BOOLEAN changed=a->AodSettings.Battery && battery!=a->AodShownBattery;
        if(changed && a->AodBuffers[1].Mdl &&
           (battery&a->AodShownBattery&QCB_DISPLAY_VALID) &&
           ((battery^a->AodShownBattery)&QCB_DISPLAY_CHARGING)) {
            a->AodPreviousBattery=a->AodShownBattery;
            a->AodTransitionStart=now;
        }
        if(changed) {
            if(!(battery&QCB_DISPLAY_VALID))a->AodTransitionStart=0;
            a->AodShownBattery=battery;
        }
        if(changed || a->AodTransitionStart || (a->AodDue && now>=a->AodDue)) {
            ULONG progress=255;
            if(a->AodTransitionStart)
                progress=(ULONG)(min(now-a->AodTransitionStart,AOD_TRANSITION_TICKS)*255/AOD_TRANSITION_TICKS);
            NTSTATUS status=A830DpuResume(a);
            if(NT_SUCCESS(status)) {
                a->AodFrame=A830DpuAodBackBuffer(a);
                if(!a->AodFrame)status=STATUS_DEVICE_BUSY;
                else {
                    AodDraw(a,battery,a->AodPreviousBattery,progress);
                    status=A830DpuAodFrame(a,a->AodFrame->Physical);
                }
            }
            if(progress==255)a->AodTransitionStart=0;
            if(!NT_SUCCESS(status))a->AodDue=KeQueryInterruptTime()+10000000ULL;
        }
        due=a->AodTransitionStart?min(a->AodDue,now+AOD_FRAME_TICKS):a->AodDue;
    }
    UnlockPanel(a);
    return due;
}

static VOID Reference(PVOID context) {UNREFERENCED_PARAMETER(context);}
static NTSTATUS Levels(PVOID context,ULONG bytes,PUCHAR count,PUCHAR levels) {
    UNREFERENCED_PARAMETER(context);*count=101;if(bytes<101)return STATUS_BUFFER_TOO_SMALL;
    for(ULONG i=0;i<101;i++)levels[i]=(UCHAR)i;return STATUS_SUCCESS;
}
static NTSTATUS Get(PVOID context,PUCHAR brightness) {*brightness=((A830_ADAPTER *)context)->Brightness;return STATUS_SUCCESS;}
static USHORT Target(A830_ADAPTER *a) {
    if(a->AodActive)return (USHORT)(1+(a->AodSettings.Brightness-1)*(0xdbbu-1)/99);
    if(ReadAcquire(&a->DisplayBlanked) || ReadAcquire(&a->DisplayOverrides))return 0;
    ULONG level=a->Brightness;
    if(!a->HdrEnabled)return A830BacklightLevel((UCHAR)level);
    if(a->HbmCheck && level==100)return 4094;
    ULONG scale=200+3*level;
    return (USHORT)(1+(level*5*(0xDBBu-1)+scale/2)/scale);
}
static NTSTATUS Adjust(A830_ADAPTER *a,BOOLEAN off) {
    LONGLONG position=0,origin=0;ULONGLONG tick=0;ULONG elapsed=0,failures=0;USHORT previous=MAXUSHORT;
    NTSTATUS status=STATUS_SUCCESS;
    PEX_TIMER timer=NULL;BOOLEAN timerAttempted=FALSE;
    for(;;) {
        USHORT target=off?0:Target(a);
        if(!a->PanelOn || (!off && (a->Stopping || !a->AdapterOn || !a->MonitorOn)) || a->PanelBrightness==target)break;
        ULONGLONG now=KeQueryInterruptTime();
        if(!tick)position=(LONGLONG)a->PanelBrightness*65536;
        if(previous!=target){origin=position;elapsed=0;previous=target;}
        ULONGLONG dt=tick?(now-tick)/10000:A830_BRIGHTNESS_INTERVAL_MS;tick=now;
        elapsed=(ULONG)min(elapsed+min(max(dt,1ULL),(ULONGLONG)A830_BRIGHTNESS_MAX_ADVANCE_MS),(ULONGLONG)A830_BRIGHTNESS_DURATION_MS);
        LONGLONG t=(LONGLONG)elapsed*65536/A830_BRIGHTNESS_DURATION_MS,s=t*t/65536*(196608-2*t)/65536;
        position=origin+((LONGLONG)target*65536-origin)*s/65536;
        USHORT next=(USHORT)((position+32768)/65536);
        if(next!=a->PanelBrightness) {
            status=Send(0x51,next);
            if(NT_SUCCESS(status)){a->PanelBrightness=next;failures=0;}
            else {
                if(status!=STATUS_DEVICE_BUSY || ++failures>=3)break;
                position=(LONGLONG)a->PanelBrightness*65536;previous=MAXUSHORT;
            }
        }
        if(!timerAttempted){timer=ExAllocateTimer(NULL,NULL,EX_TIMER_HIGH_RESOLUTION);timerAttempted=TRUE;}
        if(!off)UnlockPanel(a);
        if(timer){ExSetTimer(timer,-(LONGLONG)A830_BRIGHTNESS_INTERVAL_MS*10000,0,NULL);KeWaitForSingleObject(timer,Executive,KernelMode,FALSE,NULL);}
        else {LARGE_INTEGER pause;pause.QuadPart=-(LONGLONG)A830_BRIGHTNESS_INTERVAL_MS*10000;KeDelayExecutionThread(KernelMode,FALSE,&pause);}
        if(!off) {
            LockPanel(a);
            if(a->PanelBrightness!=next){tick=0;previous=MAXUSHORT;}
        }
    }
    if(timer)ExDeleteTimer(timer,TRUE,TRUE,NULL);
    return status;
}
static VOID Fade(PDEVICE_OBJECT device,PVOID context) {
    UNREFERENCED_PARAMETER(device);A830_ADAPTER *a=context;
    LockPanel(a);
    Adjust(a,FALSE);
    a->BrightnessQueued=FALSE;KeSetEvent(&a->BrightnessIdle,IO_NO_INCREMENT,FALSE);
    UnlockPanel(a);
    A830WakeDisplay(a);
}
VOID A830BrightnessStop(A830_ADAPTER *a) {
    KeWaitForSingleObject(&a->BrightnessIdle,Executive,KernelMode,FALSE,NULL);
    LockPanel(a);
    UnlockPanel(a);
}
NTSTATUS A830DisplayRelease(A830_ADAPTER *a) {
    LockPanel(a);
    InterlockedExchange(&a->DisplayBlanked,0);
    NTSTATUS status=a->AodActive?AodLeave(a,FALSE):A830DpuResume(a);
    USHORT brightness=A830BacklightLevel(a->Brightness);
    if(NT_SUCCESS(status))status=Panel(a,TRUE);
    if(NT_SUCCESS(status))status=Send(0x51,brightness);
    if(NT_SUCCESS(status))a->PanelBrightness=brightness;
    UnlockPanel(a);return status;
}
static VOID QueueFade(A830_ADAPTER *a) {
    if(a->PanelOn && a->AdapterOn && a->MonitorOn && !a->Stopping && !a->BrightnessQueued && a->PanelBrightness!=Target(a)) {
        a->BrightnessQueued=TRUE;KeClearEvent(&a->BrightnessIdle);IoQueueWorkItem(a->BrightnessWork,Fade,DelayedWorkQueue,a);
    }
}
VOID A830BrightnessUpdate(A830_ADAPTER *a) {
    if(!a->PanelOn || a->BrightnessQueued || a->PanelBrightness==Target(a))return;
    LockPanel(a);
    QueueFade(a);
    UnlockPanel(a);
}
static NTSTATUS Set(PVOID context,UCHAR brightness) {
    A830_ADAPTER *a=context;if(brightness>100)return STATUS_INVALID_PARAMETER;
    LockPanel(a);
    if(brightness==100 && a->Brightness!=100 && KeQueryInterruptTime()>=a->HbmUntil+900000000ULL)
        a->HbmUntil=0;
    a->Brightness=brightness;QueueFade(a);
    UnlockPanel(a);return STATUS_SUCCESS;
}
NTSTATUS A830BrightnessInterface(PVOID context,PQUERY_INTERFACE query) {
    static const GUID guid={0xfde5bba4,0xb3f9,0x46fb,{0xbd,0xaa,0x07,0x28,0xce,0x31,0x00,0xb4}};
    if(!RtlEqualMemory(query->InterfaceType,&guid,sizeof(guid)) || query->Version!=1)return STATUS_NOT_SUPPORTED;
    if(query->Size<sizeof(DXGK_BRIGHTNESS_INTERFACE) || !query->Interface)return STATUS_INVALID_PARAMETER;
    DXGK_BRIGHTNESS_INTERFACE value={sizeof(value),1,context,Reference,Reference,Levels,Set,Get};
    *(DXGK_BRIGHTNESS_INTERFACE *)query->Interface=value;return STATUS_SUCCESS;
}
NTSTATUS A830AodButton(A830_ADAPTER *a,BOOLEAN wakeOnly) {
    LockPanel(a);
    LoadAodSettings(a);
    NTSTATUS status=STATUS_DEVICE_NOT_READY;
    if(!a->Stopping && a->AdapterOn && a->MonitorOn && a->PanelOn &&
       (a->AodActive || (!wakeOnly && a->AodSettings.Enabled))) {
        if(a->AodActive)status=AodLeave(a,TRUE);
        else {
            status=A830DpuResume(a);
            if(NT_SUCCESS(status))status=AodEnter(a);
        }
        QueueFade(a);
    }
    UnlockPanel(a);
    A830WakeDisplay(a);
    return status;
}
NTSTATUS A830DisplayPower(A830_ADAPTER *a,ULONG uid,BOOLEAN on) {
    if(uid && uid!=DISPLAY_ADAPTER_HW_ID)return STATUS_SUCCESS;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    LockPanel(a);
    if(uid && !on && a->AdapterOn)InterlockedIncrement(&a->Hardware.SuspendCount);
    if(uid)a->AdapterOn=on;else a->MonitorOn=on;
    on=a->AdapterOn && a->MonitorOn;

    NTSTATUS status=a->AodActive?AodLeave(a,FALSE):A830DpuResume(a);
    if(NT_SUCCESS(status)) {
        if(a->PanelOn && !on)status=Adjust(a,TRUE);
        if(NT_SUCCESS(status))status=Panel(a,on);
        if(on && NT_SUCCESS(status))QueueFade(a);
    }
    UnlockPanel(a);
    A830WakeDisplay(a);return status;
}

#include "fingerprint.inc"
