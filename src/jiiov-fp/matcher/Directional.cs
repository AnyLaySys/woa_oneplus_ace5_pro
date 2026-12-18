static partial class Program {
    static bool directional;
    // Local gradient structure tensor, followed by interpolation along the
    // ridge tangent. Avoid mixing neighbouring ridges or crossing singularities.
    static double[] SmoothRidges(double[] input){
        var dst=(double[])input.Clone();
        for(int y=6;y<Side-6;y++)for(int x=6;x<Side-6;x++){
            double a=0,b=0,c=0;
            for(int j=-5;j<=5;j+=2)for(int i=-5;i<=5;i+=2){
                int k=(y+j)*Side+x+i;
                double u=input[k+1]-input[k-1],v=input[k+Side]-input[k-Side];
                a+=u*u;b+=v*v;c+=u*v;
            }
            double coherence=Math.Sqrt((a-b)*(a-b)+4*c*c)/(a+b+1);
            double angle=0.5*Math.Atan2(2*c,a-b);
            var (sn,cs)=Math.SinCos(angle);
            double sum=0;
            for(int i=-5;i<=5;i++){
                double u=x-i*sn,v=y+i*cs;
                int left=(int)u,top=(int)v;
                int pos=left+top*Side;
                u-=left;v-=top;
                sum+=(6-Math.Abs(i))*((1-v)*((1-u)*input[pos]+u*input[pos+1])
                    +v*((1-u)*input[pos+Side]+u*input[pos+Side+1]));
            }
            int at=y*Side+x;
            dst[at]+=Math.Clamp(1.4*coherence,0.0,0.9)*(sum/36-input[at]);
        }
        return dst;
    }
}
