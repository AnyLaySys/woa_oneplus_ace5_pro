#pragma once
#include <algorithm>
#include <cmath>

namespace illumination {
constexpr int side=168, count=side*side;
struct Scratch {float rows[count],low[count];unsigned short adjusted[count];};
inline void blur(float *src,float *dst){
    for(int y=0;y<side;y++){
        double sum=0;
        for(int x=-10;x<side;x++){
            if(x+10<side)sum+=src[y*side+x+10];
            if(x>10)sum-=src[y*side+x-11];
            if(x>=0)dst[x*side+y]=float(sum/(std::min(side-1,x+10)-std::max(0,x-10)+1));
        }
    }
}
inline bool normalize(const unsigned short *image,Scratch &work){
    for(int i=0;i<count;i++)work.low[i]=float(image[i]);
    for(int pass=0;pass<2;pass++){
        blur(work.low,work.rows);
        blur(work.rows,work.low);
    }
    double mean=0;
    for(int y=24;y<144;y++)for(int x=24;x<144;x++)mean+=work.low[y*side+x]-256.f;
    int level=int(mean/14400);
    if(level<100 || level>=950)return false;
    for(int i=0;i<count;i++){
        float light=work.low[i]-256.f;
        float gain=std::clamp(950.f/std::max(1.f,light),1.f,2.75f);
        gain=1+(gain-1)*std::clamp((light-60.f)/120.f,0.f,1.f);
        float residual=image[i]-work.low[i];
        work.adjusted[i]=(unsigned short)std::clamp(std::round(1536.f+gain*residual),0.f,4095.f);
    }
    return true;
}
}
