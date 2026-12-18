#pragma once
#define JV_WIDTH 168u
#define JV_HEIGHT 168u
#define JV_LINE (JV_WIDTH*3u/2u)
#define JV_PACKET (3u+JV_HEIGHT*(JV_LINE+1u))
typedef struct {
    ULONG Step, Exposure, Work, Ready, Polls, Lines;
} JV_FRAME_STATS;

#ifdef JV_RAW_IMPL
static UCHAR JvCrc(const UCHAR *p, ULONG n) {
    ULONG crc=255;
    for (ULONG i=0;i<n;++i) {
        crc^=p[i];
        for (ULONG b=0;b<8;++b) crc=((crc<<1)^((crc&128)?7u:0u))&255u;
    }
    return (UCHAR)crc;
}

static NTSTATUS JvUnpack(const UCHAR *p,ULONG size,JV_FRAME_STATS *r,USHORT *dst) {
    if (!p || !r || !dst || size!=JV_PACKET) return STATUS_INVALID_PARAMETER;
    r->Lines=0;
    for (ULONG y=0;y<JV_HEIGHT;++y) {
        const UCHAR *line=p+3+y*(JV_LINE+1);
        if (JvCrc(line,JV_LINE)==line[JV_LINE]) ++r->Lines;
    }
    if (!(p[2]&1) || r->Lines!=JV_HEIGHT) return STATUS_DEVICE_DATA_ERROR;
    for (ULONG y=0;y<JV_HEIGHT;++y) {
        const UCHAR *line=p+3+y*(JV_LINE+1);
        for (ULONG i=0;i<JV_LINE;i+=3) {
            *dst++=(USHORT)(((ULONG)line[i]<<4)|(line[i+2]>>4));
            *dst++=(USHORT)(((ULONG)line[i+1]<<4)|(line[i+2]&15));
        }
    }
    return STATUS_SUCCESS;
}
#endif
