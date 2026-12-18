#pragma once
#include <math.h>

template<class Visit> static int countRidges(const unsigned short *p,Visit visit) {
    const int n=24;
    double tile[n][n],cs[12*12][n],sn[12*12][n];
    for(int d=0;d<12;d++) for(int period=5;period<=16;period++){
        int k=d*12+period-5;
        for(int x=0;x<n;x++){
            double t=6.283185307179586*x*cos(d*3.141592653589793/12)/period;
            cs[k][x]=cos(t); sn[k][x]=sin(t);
        }
    }
    int good=0;
    for(int by=0;by<5;by++) for(int bx=0;bx<5;bx++){
        double power=0,avg=0;
        for(int y=0;y<n;y++) for(int x=0;x<n;x++){
            int pos=(24+n*by+y)*168+24+n*bx+x;
            double nearSum=0,wideSum=0;
            for(int j=-6;j<=6;j++) for(int i=-6;i<=6;i++){
                double v=p[pos+j*168+i];
                wideSum+=v;
                if(j>=-1 && j<=1 && i>=-1 && i<=1) nearSum+=v;
            }
            tile[y][x]=nearSum/9-wideSum/169;
            avg+=tile[y][x];
        }
        avg/=n*n;
        for(auto &row:tile) for(double &v:row){ v-=avg; power+=v*v; }
        double best=0;
        int spacing=0;
        for(int d=0;d<12;d++) for(int period=5;period<=16;period++){
            int k=d*12+period-5, l=((d+6)%12)*12+period-5;
            double re=0,im=0;
            for(int y=0;y<n;y++){
                double a=0,b=0;
                for(int x=0;x<n;x++){a+=tile[y][x]*cs[k][x]; b+=tile[y][x]*sn[k][x];}
                double u=cs[l][y],v=(d<6?-1:1)*sn[l][y];
                re+=a*u-b*v; im+=a*v+b*u;
            }
            double peak=2*(re*re+im*im)/(n*n*(power+1e-9));
            if(peak>best){best=peak;spacing=period;}
        }
        double rms=sqrt(power/(n*n));
        bool valid=rms>=8 && best>=.25;
        good+=valid;
        visit(bx,by,rms,best,spacing,valid);
    }
    SecureZeroMemory(tile,sizeof(tile));
    return good;
}
