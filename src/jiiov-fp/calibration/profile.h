#pragma once
#include <stddef.h>
#include <stdint.h>
namespace jvcal {
constexpr int W=168,N=W*W;
using Pixel=uint16_t;
struct Profile {
    uint32_t format,exposure,brightness,chip;
    Pixel dark[N],span[N];
    uint8_t bad[N];
    uint32_t check;
    uint32_t checksum() const {
        uint32_t h=2166136261u;
        const uint8_t *p=reinterpret_cast<const uint8_t*>(this);
        for(size_t i=0;i<sizeof(*this)-4;i++) h=(h^p[i])*16777619u;
        return h;
    }
    bool valid() const {
        if(format!=0x3143564a || exposure!=2048 || brightness!=100 || chip!=0x5446 || check!=checksum()) return false;
        for(int i=0;i<N;i++) if(dark[i]>4095 || span[i]>4095 || (!bad[i] && span[i]<100)) return false;
        return true;
    }
};
inline int median(int *a,int n){
    for(int i=1;i<n;i++){
        int v=a[i],j=i;
        while(j && a[j-1]>v){a[j]=a[j-1];--j;}
        a[j]=v;
    }
    return a[n/2];
}
inline bool apply(const Profile &p,const Pixel *src,Pixel *dst) {
    if(!p.valid() || src==dst) return false;
    for(int i=0;i<N;i++){
        if(p.bad[i]) {dst[i]=0;continue;}
        int v=(int(src[i])-p.dark[i])*1600;
        v=256+(v+p.span[i]/2)/p.span[i];
        dst[i]=Pixel(v<0?0:v>4095?4095:v);
    }
    for(int i=0;i<N;i++) if(p.bad[i]){
        int y=i/W,x=i%W,a[24],n=0;
        for(int j=y-2;j<=y+2;j++)for(int k=x-2;k<=x+2;k++)
            if(j>=0 && j<W && k>=0 && k<W && !p.bad[j*W+k]) a[n++]=dst[j*W+k];
        if(n>=3) dst[i]=Pixel(median(a,n));
        else if(x>=24 && x<144 && y>=24 && y<144) return false;
    }
    return true;
}
}
