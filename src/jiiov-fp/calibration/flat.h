#pragma once
#include "profile.h"
namespace jvcal {
constexpr int K=4;
struct Series {
    uint32_t count;
    uint32_t sum[N],sq[N];
    void add(const Pixel *p) {
        for(int i=0;i<N;i++){sum[i]+=p[i];sq[i]+=uint32_t(p[i])*p[i];}
        count++;
    }
    int mean(int i) const {return int((sum[i]+K/2)/K);}
    double variance(int i) const {
        double v=double(sum[i])/K;
        return double(sq[i])/K-v*v;
    }
};
struct Run {Series dark,light;};
static bool fit(const Run &run,Profile &p) {
    if(run.dark.count!=K || run.light.count!=K) return false;
    p.format=0x3143564a;p.exposure=2048;p.brightness=100;p.chip=0x5446;
    int count=0,inner=0;
    for(int i=0;i<N;i++){
        int d=run.dark.mean(i),s=run.light.mean(i)-d;
        p.dark[i]=Pixel(d);p.span[i]=Pixel(s>0?s:0);
    }
    for(int i=0;i<N;i++){
        int y=i/W,x=i%W,d=p.dark[i],s=p.span[i],a[24],n=0;
        for(int j=y-2;j<=y+2;j++)for(int k=x-2;k<=x+2;k++)
            if(j>=0 && j<W && k>=0 && k<W && j*W+k!=i) a[n++]=p.span[j*W+k];
        int local=median(a,n);
        bool noisy=run.dark.variance(i)>100 || run.light.variance(i)>1600;
        bool low=s<100;
        p.bad[i]=uint8_t(low || noisy || d<100 || d>600 || d+s>=4070 ||
                        s*2<local || s*2>3*local);
        if(p.bad[i]){
            ++count;
            if(x>=24 && x<144 && y>=24 && y<144) ++inner;
        }
    }
    if(count>N/10 || inner>144) return false;
    p.check=p.checksum();
    return p.valid();
}
}
