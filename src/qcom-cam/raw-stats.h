#pragma once

static UCHAR CamRawByte(const UCHAR *row,ULONG offset,ULONG companion) {
    return row[offset+((offset&256)?companion:0)];
}

static ULONG CamRawValueDual(const UCHAR *row,ULONG x,ULONG companion) {
    ULONG offset=(x/4)*5,n=x&3;
    return ((ULONG)CamRawByte(row,offset+n,companion)<<2)|((CamRawByte(row,offset+4,companion)>>(2*n))&3);
}

static VOID CamWhiteBalanceBayer(const UCHAR *raw,ULONG companion,ULONG width,ULONG height,BOOLEAN swap,ULONG gains[3]) {
    ULONG sums[3]={0},count=0;
    for(ULONG y=0;y<height;y+=64)for(ULONG x=0;x<width;x+=64) {
        const UCHAR *row=raw+y*QCAM_STRIDE;
        ULONG r=CamRawValueDual(row,x,companion),g=(CamRawValueDual(row,x+1,companion)+CamRawValueDual(row+QCAM_STRIDE,x,companion))/2,b=CamRawValueDual(row+QCAM_STRIDE,x+1,companion);
        if(swap){ULONG temporary=r;r=b;b=temporary;}
        if(r<=64||g<=64||b<=64||r>=960||g>=960||b>=960)continue;
        sums[0]+=r-64;sums[1]+=g-64;sums[2]+=b-64;count++;
    }
    if(count<16||sums[0]<count*4||sums[1]<count*4||sums[2]<count*4)return;
    for(ULONG i=0;i<3;i+=2){ULONG gain=(sums[1]*256+sums[i]/2)/sums[i];gains[i]=gain<128?128:gain>1024?1024:gain;}
}

static ULONGLONG CamExposureTargetGeometry(const UCHAR *raw,ULONG companion,ULONG sourceWidth,ULONG sourceHeight,const ULONG gains[3],ULONG zoom,ULONGLONG current) {
    ULONG width=(ULONG)(((ULONGLONG)sourceWidth<<16)/zoom),height=(ULONG)(((ULONGLONG)sourceHeight<<16)/zoom);
    ULONG left=(sourceWidth-width)/2,top=(sourceHeight-height)/2,histogram[128]={0},sum=0,count=0;
    for(ULONG y=0;y<sourceHeight;y+=64)if(y>=top&&y<top+height)
        for(ULONG x=0;x<sourceWidth;x+=64)if(x>=left&&x<left+width) {
            const UCHAR *row=raw+y*QCAM_STRIDE;
            ULONG values[3]={CamRawValueDual(row,x,companion),
                (CamRawValueDual(row,x+1,companion)+CamRawValueDual(row+QCAM_STRIDE,x,companion))/2,
                CamRawValueDual(row+QCAM_STRIDE,x+1,companion)};
            ULONG peak=0;
            for(ULONG i=0;i<3;i++) {
                ULONG signal=values[i]>64?values[i]-64:0;
                peak=max(peak,(signal*gains[i]+128)/256);
            }
            sum+=values[1]>64?values[1]-64:0;histogram[min(peak>>5,127u)]++;count++;
        }
    if(!count)return current;
    ULONG light=max(sum/count,1u),rank=(count*9+9)/10,seen=0,highlight=0;
    for(ULONG i=0;i<128;i++)if((seen+=histogram[i])>=rank){highlight=i*32+16;break;}
    ULONGLONG target=current*256/light;
    if(highlight)target=min(target,current*704/highlight);
    target=min(max(target,max(current/2,32ULL)),max(current*2,32ULL));
    return target>=current*97/100&&target<=current*103/100?current:target;
}

