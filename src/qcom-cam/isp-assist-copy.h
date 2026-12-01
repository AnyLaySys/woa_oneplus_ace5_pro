#pragma once

static BOOLEAN CamIspAssistCopy(const UCHAR *source,UCHAR *output,ULONG bytes,ULONG *copied,ULONG *interpolated,ULONG *missingChanged) {
    if(!source||!output||source==output||bytes!=1382400||!copied||!interpolated||!missingChanged)return FALSE;
    *copied=*interpolated=*missingChanged=0;
    KeMemoryBarrier();
    for(ULONG offset=0;offset<bytes;offset+=256)RtlCopyMemory(output+offset,source+offset,256);
    KeMemoryBarrier();
    for(ULONG offset=0;offset<bytes;offset+=256) {
        BOOLEAN missing=(offset&256)!=0;ULONG changed=0;
        for(ULONG i=0;i<256;i+=8) {
            ULONGLONG value;RtlCopyMemory(&value,output+offset+i,sizeof(value));
            if(missing){if(value!=0xa5a5a5a5a5a5a5a5ULL)(*missingChanged)++;}
            else if(value!=0xa5a5a5a5a5a5a5a5ULL)changed++;
        }
        if(!missing){if(!changed)return FALSE;*copied+=256;}
    }
    if(*missingChanged||*copied!=bytes/2)return FALSE;
    for(ULONG plane=0;plane<2;plane++) {
        ULONG start=plane?921600u:0u,rows=plane?360u:720u;
        for(ULONG y=0;y<rows;y++)for(ULONG x=0;x<1280;x+=256) {
            ULONG offset=start+y*1280+x;
            if(!(offset&256))continue;
            ULONG above=y?y-1:1,below=y+1<rows?y+1:rows-2;
            for(ULONG i=0;i<256;i+=8) {
                ULONGLONG a,b,value;
                RtlCopyMemory(&a,output+start+above*1280+x+i,sizeof(a));
                RtlCopyMemory(&b,output+start+below*1280+x+i,sizeof(b));
                value=(a|b)-(((a^b)&0xfefefefefefefefeULL)>>1);
                RtlCopyMemory(output+offset+i,&value,sizeof(value));
            }
            *interpolated+=256;
        }
    }
    return *copied==691200&&*interpolated==691200;
}
