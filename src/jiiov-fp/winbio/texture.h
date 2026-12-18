#pragma once
#include <cmath>
#include <algorithm>
namespace texture {
constexpr int W=156;
struct Band {float v[W*W];};
struct Descriptor {BYTE ac[13*13*34];};
struct Bank {Descriptor ref[3];};
struct Basis {
    float m[34][144];
    Basis(){
        int k=0;
        for(int u=0;u<=6;u++)for(int v=0;v<=6;v++){
            if((!u&&!v) || u*u+v*v>36)continue;
            for(int i=0;i<144;i++)
                m[k][i]=float(cos(3.141592653589793*(i%12+.5)*u/12)*
                    cos(3.141592653589793*(i/12+.5)*v/12)*sqrt(double((u?2:1)*(v?2:1)))/12);
            k++;
        }
    }
};
inline void transform(Band &b,Descriptor &d,bool encode){
    static const Basis basis;
    if(!encode)ZeroMemory(&b,sizeof(b));
    int pos=0;
    for(int y=0;y<W;y+=12)for(int x=0;x<W;x+=12)
        for(auto &row:basis.m){
            float c=0;
            if(encode){
                for(int i=0;i<144;i++)c+=row[i]*b.v[(y+i/12)*W+x+i%12];
                d.ac[pos++]=BYTE(std::clamp(128+int(nearbyint(c/4)),0,255));
            }else{
                c=float(4*(int(d.ac[pos++])-128));
                for(int i=0;i<144;i++)b.v[(y+i/12)*W+x+i%12]+=row[i]*c;
            }
        }
}
inline void quantize(Band &b,Descriptor &d){
    transform(b,d,true);
    transform(b,d,false);
}
inline void extract(const USHORT *raw,Band &b){
    for(int y=0;y<W;y++)for(int x=0;x<W;x++){
        int a=0,t=0;
        for(int j=-6;j<=6;j++)for(int i=-6;i<=6;i++){
            int v=raw[(y+6+j)*168+x+6+i];t+=v;
            if(abs(i)<=1 && abs(j)<=1)a+=v;
        }
        b.v[y*W+x]=a/9.f-t/169.f;
    }
}
struct Pose {
    float x,y,d,c,s,score;
    Pose(float X=0,float Y=0,float D=0):x(X),y(Y),d(D),c(cosf(D*.01745329252f)),s(sinf(D*.01745329252f)),score(0){}
};
inline float pixel(const Band &b,float x,float y){
    int ix=int(x),iy=int(y);
    float u=x-ix,v=y-iy;
    auto p=b.v+iy*W+ix;
    return (1-v)*(p[0]+u*(p[1]-p[0]))+v*(p[W]+u*(p[W+1]-p[W]));
}
inline float corr(const Band &a,const Band &b,const Pose &p,int left,int top,int size,int step,bool held=false){
    if(size==96 && !held){
        left=std::clamp(30-int(roundf((p.c*p.x+p.s*p.y)/2)),10,50);
        top=std::clamp(30-int(roundf((p.c*p.y-p.s*p.x)/2)),10,50);
    }
    float aa=0,bb=0,ab=0;
    int n=0;
    for(int y=top+int(held);y<top+size;y+=step){
        float x0=77.5f+p.x-p.s*(y-77.5f),y0=77.5f+p.y+p.c*(y-77.5f);
        for(int x=left;x<left+size;x+=step){
            float u=x0+p.c*(x-77.5f),v=y0+p.s*(x-77.5f);
            if(u<10||v<10||u>=145||v>=145)continue;
            float l=a.v[y*W+x],r=step==4?b.v[int(v+.5f)*W+int(u+.5f)]:pixel(b,u,v);
            aa+=l*l;bb+=r*r;ab+=l*r;n++;
        }
    }
    if(n*step*step<size*size*.65 || aa<36*n || bb<36*n)return 0;
    return ab/sqrtf(aa*bb);
}
struct Result {float score;int support,gradient;};
inline Result refine(const Band &a,const Band &b,Pose best){
    for(float step:{1.f,.5f,.25f}){
        auto c=best;best.score=-1;
        int r=step==1?2:1;
        for(int z=-r;z<=r;z++)for(int j=-r;j<=r;j++)for(int i=-r;i<=r;i++){
            Pose p(c.x+i*step,c.y+j*step,c.d+z*step);
            if(fabsf(p.d)>45)continue;
            p.score=corr(a,b,p,30,30,96,2);
            if(p.score>best.score)best=p;
        }
    }
    if(best.score<.28f)return {};
    int left=std::clamp(30-int(roundf((best.c*best.x+best.s*best.y)/2)),10,50);
    int top=std::clamp(30-int(roundf((best.c*best.y-best.s*best.x)/2)),10,50);
    Result out={};
    for(int k=0;k<16;k++){
        int x=left+24*(k%4),y=top+24*(k/4);
        Pose fit=best;
        fit.score=-1;
        for(int j=-5;j<=5;j++)for(int i=-5;i<=5;i++){
            if(i*i+j*j>25)continue;
            auto q=best;q.x+=i*.5f;q.y+=j*.5f;
            q.score=corr(a,b,q,x-4,y-4,32,2)-.003f*(i*i+j*j);
            if(q.score>fit.score)fit=q;
        }
        float s=corr(a,b,fit,x,y,24,2,true);
        out.score+=s/16;
        if(s<.4f)continue;
        out.support++;
        float aa=0,bb=0,ab=0;
        for(int j=y+3;j<y+22;j+=2)for(int i=x+2;i<x+22;i+=2){
            float u=77.5f+fit.x+fit.c*(i-77.5f)-fit.s*(j-77.5f);
            float v=77.5f+fit.y+fit.s*(i-77.5f)+fit.c*(j-77.5f);
            if(u<3||v<3||u>=152||v>=152)continue;
            int l=j*W+i;
            float ax=a.v[l+2]-a.v[l-2],ay=a.v[l+2*W]-a.v[l-2*W];
            float bx=pixel(b,u+2*fit.c,v+2*fit.s)-pixel(b,u-2*fit.c,v-2*fit.s);
            float by=pixel(b,u-2*fit.s,v+2*fit.c)-pixel(b,u+2*fit.s,v-2*fit.c);
            aa+=ax*ax+ay*ay;bb+=bx*bx+by*by;ab+=ax*bx+ay*by;
        }
        if(aa>3600&&bb>3600&&ab>.50f*sqrtf(aa*bb))out.gradient++;
    }
    return out;
}

inline Result aligned(const Band &a,const Band &b){

    Pose peaks[6];
    for(int d=-44;d<=44;d+=4){
        Pose p(0,0,float(d));
        for(int y=-48;y<=48;y+=2)for(int x=-48;x<=48;x+=2){
            p.x=float(x);p.y=float(y);
            p.score=corr(a,b,p,30,30,96,4);
            if(p.score<.16f || p.score<=peaks[5].score)continue;
            int replace=5;
            for(int i=0;i<6;i++){
                auto q=peaks[i];
                if(fabsf(p.x-q.x)<=4 && fabsf(p.y-q.y)<=4 && fabsf(p.d-q.d)<=4){
                    replace=i;break;
                }
            }
            if(p.score<=peaks[replace].score)continue;
            while(replace && peaks[replace-1].score<p.score){
                peaks[replace]=peaks[replace-1];replace--;
            }
            peaks[replace]=p;
        }
    }
    Result best={};
    for(auto &pose:peaks){
        if(!pose.score)break;
        auto m=refine(a,b,pose);
        if(m.score>best.score)best=m;
    }
    return best;
}

inline int quadrant(const Band &a,const Band &b){
    float high=0;int chosen=0;
    for(int q=0;q<4;q++)for(int d=-42;d<=42;d+=6){
        Pose p(0,0,float(q*90+d));
        for(int y=-48;y<=48;y+=4)for(int x=-48;x<=48;x+=4){
            p.x=float(x);p.y=float(y);
            float score=corr(a,b,p,30,30,96,4);
            if(score>high){high=score;chosen=q;}
        }
    }
    return chosen;
}
inline Result compare(const Band &a,const Band &b){
    int q=quadrant(a,b);
    if(!q)return aligned(a,b);
    Band rotated;
    for(int y=0;y<W;y++)for(int x=0;x<W;x++){
        int i=q==1?x*W+W-1-y:q==2?(W-1-y)*W+W-1-x:(W-1-x)*W+y;
        rotated.v[y*W+x]=b.v[i];
    }
    auto result=aligned(a,rotated);
    SecureZeroMemory(&rotated,sizeof(rotated));
    return result;
}
}
