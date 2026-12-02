#pragma once

static BOOLEAN CamIspAssistCopyGeometry(const UCHAR *source,UCHAR *output,ULONG width,ULONG height,ULONG stride,
    ULONG *copied,ULONG *interpolated,ULONG *missingChanged) {
    if(!source||!output||source==output||width<160||width>4096||(width&7)||height<120||height>3072||(height&1)||
       stride<width||stride>4352||(stride&255)||!(stride&256)||!copied||!interpolated||!missingChanged)return FALSE;
    *copied=*interpolated=*missingChanged=0;
    KeMemoryBarrier();
    for(ULONG plane=0;plane<2;plane++) {
        ULONG start=plane?stride*height:0,packed=plane?width*height:0,rows=height>>plane;
        for(ULONG y=0;y<rows;y++)for(ULONG x=0;x<width;x+=256) {
            ULONG offset=start+y*stride+x,span=min(256,width-x),changed=0;
            BOOLEAN missing=(offset&256)!=0;
            for(ULONG i=0;i<span;i+=8) {
                ULONGLONG value;RtlCopyMemory(&value,source+offset+i,sizeof(value));
                if(value!=0xa5a5a5a5a5a5a5a5ULL){if(missing)(*missingChanged)++;else changed++;}
            }
            if(!missing) {
                if(!changed)return FALSE;
                RtlCopyMemory(output+packed+y*width+x,source+offset,span);*copied+=span;continue;
            }
            ULONG above=y?y-1:1,below=y+1<rows?y+1:rows-2;
            for(ULONG i=0;i<span;i+=8) {
                ULONGLONG a,b,value;
                RtlCopyMemory(&a,source+start+above*stride+x+i,sizeof(a));
                RtlCopyMemory(&b,source+start+below*stride+x+i,sizeof(b));
                value=(a|b)-(((a^b)&0xfefefefefefefefeULL)>>1);
                RtlCopyMemory(output+packed+y*width+x+i,&value,sizeof(value));
            }
            *interpolated+=span;
        }
    }
    KeMemoryBarrier();
    return !*missingChanged&&*copied+*interpolated==width*height*3/2;
}

static BOOLEAN CamIspAssistCopy(const UCHAR *source,UCHAR *output,ULONG bytes,ULONG *copied,ULONG *interpolated,ULONG *missingChanged) {
    return bytes==1382400&&CamIspAssistCopyGeometry(source,output,1280,720,1280,copied,interpolated,missingChanged);
}
