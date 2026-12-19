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
inline void extract(const USHORT *raw,Band &b){
    int sums[168]={};
    for(int y=0;y<W;y++){
        int wide=0;
        for(int x=0;x<168;x++){
            auto p=raw+y*168+x;
            if(!y)for(int i=0;i<13;i++)sums[x]+=p[i*168];
            else sums[x]+=p[12*168]-p[-168];
            wide+=sums[x];
            if(x>=13)wide-=sums[x-13];
            if(x<12)continue;
            int nearby=0;
            for(int i=5;i<=7;i++)
                nearby+=p[i*168-7]+p[i*168-6]+p[i*168-5];
            b.v[y*W+x-12]=nearby/9.f-wide/169.f;
        }
    }
    SecureZeroMemory(sums,sizeof(sums));
}
struct Pose {
    float x,y,d,c,s,score;
    float xx=0,yy=0,xy=0;
    static int origin(float offset){return std::clamp(30-int(roundf(offset/2)),10,50);}
    int left()const{return origin(c*x+s*y);}
    int top()const{return origin(c*y-s*x);}
    struct Matrix {float ux,uy,vx,vy;};
    Matrix matrix()const{return {c*(1+xx)-s*xy,c*xy-s*(1+yy),s*(1+xx)+c*xy,s*xy+c*(1+yy)};}
    Pose(float X=0,float Y=0,float D=0):x(X),y(Y),d(D),c(cosf(D*.01745329252f)),s(sinf(D*.01745329252f)),score(0){}
};
inline float pixel(const Band &b,float x,float y){
    int ix=int(x),iy=int(y);
    float u=x-ix,v=y-iy;
    auto p=b.v+iy*W+ix;
    return (1-v)*(p[0]+u*(p[1]-p[0]))+v*(p[W]+u*(p[W+1]-p[W]));
}
inline void prepare(Band &b,Descriptor &descriptor,bool encode=false){
    if(encode)transform(b,descriptor,true);
    transform(b,descriptor,false);
    Band work;
    for(int y=2;y<W-2;y++)for(int x=2;x<W-2;x++){
        auto p=b.v+y*W+x;
        float v=0;
        for(int j=-2;j<=2;j++){
            auto q=p+j*W;
            v+=(q[-2]+q[2]+4*(q[-1]+q[1])+6*q[0])*(j==0?6:abs(j)==1?4:1);
        }
        work.v[y*W+x]=v/256;
    }
    for(int y=8;y<W-8;y++)for(int x=8;x<W-8;x++){
        float xx=0,xy=0,yy=0,sum=0,sq=0;
        int k=y*W+x;
        for(int j=-5;j<=5;j+=2)for(int i=-5;i<=5;i+=2){
            auto p=work.v+k+j*W+i;
            float dx=p[1]-p[-1],dy=p[W]-p[-W];
            xx+=dx*dx;xy+=dx*dy;yy+=dy*dy;
            sum+=*p;sq+=p[0]*p[0];
        }
        float a=xx-yy,d=2*xy,r=sqrtf(a*a+d*d);
        float u=sqrtf(std::max(0.f,.5f-.5f*a/(r+1)));
        float v=-copysignf(sqrtf(std::max(0.f,.5f+.5f*a/(r+1))),d);
        float value=work.v[k],smooth=7*value;
        for(int i=1;i<=6;i++)
            smooth+=(7-i)*(pixel(work,x+i*u,y+i*v)+pixel(work,x-i*u,y-i*v));
        float mean=sum/36;
        float gain=32/sqrtf(std::max(0.f,sq/36-mean*mean)+36);
        float strength=std::min(1.f,1.6f*r/(xx+yy+1));
        float response=(value+(smooth/49-value)*strength-mean)*gain;
        b.v[k]=response/sqrtf(1+response*response/2500);
    }
    SecureZeroMemory(&work,sizeof(work));
}
inline float corr(const Band &a,const Band &b,const Pose &p,int left,int top,int size,int step,bool held=false){
    float aa=0,bb=0,ab=0;
    int n=0;
    auto [ux,uy,vx,vy]=p.matrix();
    for(int y=top+int(held);y<top+size;y+=step){
        float x0=77.5f+p.x+uy*(y-77.5f),y0=77.5f+p.y+vy*(y-77.5f);
        for(int x=left;x<left+size;x+=step){
            float u=x0+ux*(x-77.5f),v=y0+vx*(x-77.5f);
            if(u<10||v<10||u>=145||v>=145)continue;
            float l=a.v[y*W+x],r=step==4?b.v[int(v+.5f)*W+int(u+.5f)]:pixel(b,u,v);
            aa+=l*l;bb+=r*r;ab+=l*r;n++;
        }
    }
    if(n*step*step<size*size*.65 || aa<36*n || bb<36*n)return 0;
    return ab/sqrtf(aa*bb);
}
inline float globalCorr(const Band &a,const Band &b,const Pose &p,int step=2,bool held=false){
    return corr(a,b,p,p.left(),p.top(),96,step,held);
}
inline bool repetitive(const Band &a){
    for(int y=0;y<=16;y++)for(int x=-16;x<=16;x++){
        if(x*x+y*y<36)continue;
        if(globalCorr(a,a,Pose(float(x),float(y)))>=.80f)return true;
    }
    return false;
}
enum class Vote {None,Candidate,Match};
inline Vote classify(float score,int support,int gradient){
    if(score>=.81f && support==16 && gradient==16)return Vote::Match;
    return score>=.75f && support>=15 && gradient>=12?Vote::Candidate:Vote::None;
}
inline Vote refine(const Band &a,const Band &b,Pose best){
    for(float step:{1.f,.5f,.25f}){
        auto c=best;best.score=-1;
        int r=step==1?2:1;
        for(int z=-r;z<=r;z++)for(int j=-r;j<=r;j++)for(int i=-r;i<=r;i++){
            Pose p(c.x+i*step,c.y+j*step,c.d+z*step);
            if(fabsf(p.d)>45)continue;
            p.score=globalCorr(a,b,p);
            if(p.score>best.score)best=p;
        }
    }
    if(best.score<.55f)return {};
    for(float step:{.02f,.01f,.005f}){
        for(auto axis:{&Pose::xx,&Pose::yy,&Pose::xy}){
            auto center=best;
            for(float sign:{-1.f,1.f}){
                auto q=center;
                q.*axis+=sign*step;
                if(fabsf(q.xy)>.021f)continue;
                q.score=globalCorr(a,b,q)-10*(q.xx*q.xx+q.yy*q.yy+2*q.xy*q.xy);
                if(q.score>best.score)best=q;
            }
        }
    }
    int left=best.left(),top=best.top();
    int support=0,gradient=0;
    float score=0;
    float drift=0;
    float dxs[16]={},dys[16]={};
    auto [ux,uy,vx,vy]=best.matrix();
    for(int k=0;k<16;k++){
        int x=left+24*(k%4),y=top+24*(k/4);
        Pose fit=best;
        for(float step:{1.f,.5f,.25f}){
            auto center=fit;
            int r=step==1?3:1;
            fit.score=-1;
            for(int j=-r;j<=r;j++)for(int i=-r;i<=r;i++){
                auto q=center;q.x+=i*step;q.y+=j*step;
                float dx=q.x-best.x,dy=q.y-best.y,dist=dx*dx+dy*dy;
                if(dist>9)continue;
                q.score=corr(a,b,q,x-2,y-2,28,2)-.009f*dist;
                if(q.score>fit.score)fit=q;
            }
        }
        dxs[k]=fit.x-best.x;dys[k]=fit.y-best.y;
        for(int delta:{1,4})if(delta==1?k%4!=0:k>=4){
            float dx=dxs[k]-dxs[k-delta],dy=dys[k]-dys[k-delta];
            drift+=(dx*dx+dy*dy)/24;
        }
    }
    if(drift>4.f)return {};
    float check=0;
    for(int k=0;k<16;k++){
        int x=left+24*(k%4),y=top+24*(k/4);
        int n=0;
        auto predicted=best;
        for(int h:{-4,-1,1,4}){
            int j=k+h;
            if(j<0 || j>=16 || abs(k%4-j%4)>1)continue;
            predicted.x+=dxs[j];predicted.y+=dys[j];n++;
        }
        predicted.x=best.x+(predicted.x-best.x)/n;
        predicted.y=best.y+(predicted.y-best.y)/n;
        check+=corr(a,b,predicted,x,y,24,2,true)/16;
        auto fit=best;
        fit.x+=dxs[k];fit.y+=dys[k];
        float s=corr(a,b,fit,x,y,24,2,true);
        score+=s/16;
        if(s<.4f){
            if(support<k)return {};
            continue;
        }
        support++;
        float aa=0,bb=0,ab=0;
        for(int j=y+3;j<y+22;j+=2)for(int i=x+2;i<x+22;i+=2){
            float u=77.5f+fit.x+ux*(i-77.5f)+uy*(j-77.5f);
            float v=77.5f+fit.y+vx*(i-77.5f)+vy*(j-77.5f);
            if(u<3||v<3||u>=152||v>=152)continue;
            int l=j*W+i;
            float ax=a.v[l+2]-a.v[l-2],ay=a.v[l+2*W]-a.v[l-2*W];
            float bx=pixel(b,u+2*ux,v+2*vx)-pixel(b,u-2*ux,v-2*vx);
            float by=pixel(b,u+2*uy,v+2*vy)-pixel(b,u-2*uy,v-2*vy);
            aa+=ax*ax+ay*ay;bb+=bx*bx+by*by;ab+=ax*bx+ay*by;
        }
        if(aa>3600&&bb>3600&&ab>.50f*sqrtf(aa*bb))gradient++;
        if(k-gradient>=4)return {};
    }
    score-=.05f*(16-support);
    auto vote=classify(score,support,gradient);
    if(vote==Vote::None || check<.70f || best.score+globalCorr(a,b,best,2,true)+2*check<2.8f)return {};
    return vote;
}
inline Vote aligned(const Band &a,const Band &b){
    if(auto vote=refine(a,b,Pose());vote!=Vote::None)return vote;
    Pose peaks[6];
    for(int d=-44;d<=44;d+=4){
        Pose p(0,0,float(d));
        for(int y=-48;y<=48;y+=2)for(int x=-48;x<=48;x+=2){
            p.x=float(x);p.y=float(y);
            p.score=globalCorr(a,b,p,4);
            if(p.score<.16f || p.score<=peaks[5].score)continue;
            int replace=5;
            for(int i=0;i<6;i++){
                const auto &q=peaks[i];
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
    for(auto &pose:peaks){
        if(!pose.score)break;
        if(auto vote=refine(a,b,pose);vote!=Vote::None)return vote;
    }
    return {};
}
inline int quadrant(const Band &a,const Band &b){
    float high=0;int chosen=0;
    for(int q=0;q<4;q++)for(int d=-42;d<=42;d+=6){
        Pose p(0,0,float(q*90+d));
        for(int y=-48;y<=48;y+=4)for(int x=-48;x<=48;x+=4){
            p.x=float(x);p.y=float(y);
            float score=globalCorr(a,b,p,4);
            if(score>high){high=score;chosen=q;}
        }
    }
    return chosen;
}
inline Vote compareReference(const Band &a,const Band &b){
    if(repetitive(a))return {};
    auto upright=aligned(a,b);
    if(upright!=Vote::None)return upright;
    int q=quadrant(a,b);
    if(!q)return {};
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
