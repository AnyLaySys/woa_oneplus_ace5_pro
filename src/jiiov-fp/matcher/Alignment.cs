// In-memory registration of 156x156 band-pass images. No reference image is stored.
static class Alignment {
    const int W=156;
    internal readonly record struct Pose(double X,double Y,double Angle) {
        public readonly double C=Math.Cos(Angle*Math.PI/180), S=Math.Sin(Angle*Math.PI/180);
    }
    internal readonly record struct Shift(double X,double Y);
    internal sealed record Result(Pose Pose,Shift[] Grid,double Rigid,double Score,int Support,int Left,int Top) {
        public bool Accepted => Score>=0.65 && Support>=14;
        public bool CanAverage => Score>=0.80 && Support>=15 && Math.Abs(Pose.X)<=8 && Math.Abs(Pose.Y)<=8 && Math.Abs(Pose.Angle)<=5;
    }
    static double Pixel(double[] b,double x,double y) {
        int i=(int)x,j=(int)y,k=j*W+i;
        double u=x-i,v=y-j;
        return (1-v)*(b[k]+u*(b[k+1]-b[k]))+v*(b[k+W]+u*(b[k+W+1]-b[k+W]));
    }
    static Shift Flow(Shift[] grid,int x,int y) {
        double u=Math.Clamp((x-41.5)/24,0,3),v=Math.Clamp((y-41.5)/24,0,3);
        int i=Math.Min(2,(int)u),j=Math.Min(2,(int)v),k=4*j+i;
        u-=i;v-=j;
        var a=grid[k];var b=grid[k+1];var c=grid[k+4];var d=grid[k+5];
        return new((1-v)*((1-u)*a.X+u*b.X)+v*((1-u)*c.X+u*d.X),
                   (1-v)*((1-u)*a.Y+u*b.Y)+v*((1-u)*c.Y+u*d.Y));
    }
    // Fit on alternate rows in each block. Score the interpolated deformation
    // on the other rows. Reject windows dominated by missing pixels or noise.
    static double Corr(double[] a,double[] b,Pose p,int left,int top,int size,int step,
                       Shift delta=default,Shift[]? grid=null,bool evaluate=false,int originX=30,int originY=30) {
        double ab=0,aa=0,bb=0;
        int n=0;
        for(int y=top+(evaluate?1:0);y<top+size;y+=step){
            double x0=77.5+p.X-p.S*(y-77.5)+delta.X;
            double y0=77.5+p.Y+p.C*(y-77.5)+delta.Y;
            for(int x=left;x<left+size;x+=step){
                double u=x0+p.C*(x-77.5),v=y0+p.S*(x-77.5);
                if(grid!=null){var f=Flow(grid,x-originX+30,y-originY+30);u+=f.X;v+=f.Y;}
                if(u<10 || v<10 || u>=145 || v>=145) continue;
                double av=a[y*W+x],bv=step>=4?b[(int)(v+0.5)*W+(int)(u+0.5)]:Pixel(b,u,v);
                ab+=av*bv;aa+=av*av;bb+=bv*bv;n++;
            }
        }
        if(n==0 || n*step*step<size*size*0.65 || aa<36*n || bb<36*n)return 0;
        return ab/Math.Sqrt(aa*bb);
    }
    static List<Pose> Seeds(double[] a,double[] b,int limit) {
        var ranked=new List<(double score,Pose pose)>();
        for(int d=-limit;d<=limit;d+=4)
            for(int y=-40;y<=40;y+=2)
                for(int x=-40;x<=40;x+=2){
                    var p=new Pose(x,y,d);
                    double s=Corr(a,b,p,30,30,96,4);
                    if(s>0.16)ranked.Add((s,p));
                }
        ranked.Sort((x,y)=>y.score.CompareTo(x.score));
        List<Pose> seeds=[];
        foreach(var (_,p) in ranked){
            if(seeds.Any(q=>Math.Abs(p.X-q.X)<=4 && Math.Abs(p.Y-q.Y)<=4 && Math.Abs(p.Angle-q.Angle)<=4))continue;
            seeds.Add(p);
            if(seeds.Count==5)break;
        }
        return seeds;
    }
    static Pose Refine(double[] a,double[] b,Pose seed) {
        var best=seed;
        foreach(double scale in new[]{1.0,0.5,0.25}){
            var center=best;
            int r=scale==1?2:1;
            double high=-1;
            for(int k=-r;k<=r;k++) for(int j=-r;j<=r;j++) for(int i=-r;i<=r;i++){
                var p=new Pose(center.X+i*scale,center.Y+j*scale,center.Angle+k*scale);
                if(Math.Abs(p.Angle)>45)continue;
                double s=Corr(a,b,p,30,30,96,2);
                if(s>high){high=s;best=p;}
            }
        }
        return best;
    }
    static Shift[] Fit(double[] a,double[] b,Pose p,int left,int top,bool wide) {
        var grid=new Shift[16];
        foreach(double scale in wide?new[]{1.0,0.5,0.25}:new[]{1.0,0.5}) {
            var next=new Shift[16];
            for(int k=0;k<16;k++){
                int x=k%4,y=k/4;
                var center=grid[k];
                double best=-1;
                int r=scale==1?3:1;
                for(int j=-r;j<=r;j++)for(int i=-r;i<=r;i++){
                    var f=new Shift(center.X+scale*i,center.Y+scale*j);
                    double norm=f.X*f.X+f.Y*f.Y;
                    if(norm>12.25)continue;
                    double value=Corr(a,b,p,left-4+24*x,top-4+24*y,32,2,f)-0.012*norm;
                    if(value>best){best=value;next[k]=f;}
                }
            }
            // Pull each node toward adjacent nodes to limit ridge-to-ridge jumps.
            for(int k=0;k<16;k++){
                double dx=0,dy=0,w=0;
                for(int j=0;j<16;j++){
                    if(Math.Abs(k%4-j%4)+Math.Abs(k/4-j/4)>1)continue;
                    double weight=k==j?5:1;
                    dx+=weight*next[j].X;dy+=weight*next[j].Y;w+=weight;
                }
                grid[k]=new(dx/w,dy/w);
            }
        }
        return grid;
    }
    internal static Result Register(double[] a,double[] b,bool wide=false) {
        if(a.Length!=W*W || b.Length!=W*W)throw new ArgumentException("Unexpected sensor dimensions");
        Result best=new(new(0,0,0),new Shift[16],0,0,0,30,30);
        foreach(var seed in Seeds(a,b,wide?44:24)){
            var p=Refine(a,b,seed);
            // Midpoint of image A and the inverse-transformed center of B.
            // Keep all 16 tiles, with a fixed 96x96 scoring footprint.
            int left=Math.Clamp(30-(int)Math.Round((p.C*p.X+p.S*p.Y)/2),10,50);
            int top=Math.Clamp(30-(int)Math.Round((p.C*p.Y-p.S*p.X)/2),10,50);
            double rigid=Corr(a,b,p,left,top,96,2,evaluate:true);
            if(rigid<0.24 || rigid+0.40<best.Score)continue;
            var grid=Fit(a,b,p,left,top,wide);
            double score=Corr(a,b,p,left,top,96,2,grid:grid,evaluate:true,originX:left,originY:top);
            if(score<rigid+0.01){Array.Clear(grid);score=rigid;}
            int support=0;
            for(int y=top;y<top+96;y+=24) for(int x=left;x<left+96;x+=24)
                if(Corr(a,b,p,x,y,24,2,grid:grid,evaluate:true,originX:left,originY:top)>=0.40) support++;
            var candidate=new Result(p,grid,rigid,score,support,left,top);
            if((candidate.Accepted && !best.Accepted) || (candidate.Accepted==best.Accepted && score>best.Score))
                best=candidate;
        }
        return best;
    }
    internal static double[] Warp(double[] b,Result r) {
        if(!r.Accepted)throw new InvalidOperationException("Insufficient stable overlap");
        var a=new double[W*W];
        var p=r.Pose;
        for(int y=0;y<W;y++)for(int x=0;x<W;x++){
            var f=Flow(r.Grid,x-r.Left+30,y-r.Top+30);
            double u=77.5+p.X+p.C*(x-77.5)-p.S*(y-77.5)+f.X;
            double v=77.5+p.Y+p.S*(x-77.5)+p.C*(y-77.5)+f.Y;
            if(u>=0 && v>=0 && u<W-1 && v<W-1)a[y*W+x]=Pixel(b,u,v);
        }
        return a;
    }
    internal static void Average(double[] a,double[] b,Result r) {
        if(!r.CanAverage)throw new InvalidOperationException("Insufficient stable overlap");
        var p=r.Pose;
        for(int y=0;y<W;y++)for(int x=0;x<W;x++){
            var f=Flow(r.Grid,x-r.Left+30,y-r.Top+30);
            double u=77.5+p.X+p.C*(x-77.5)-p.S*(y-77.5)+f.X;
            double v=77.5+p.Y+p.S*(x-77.5)+p.C*(y-77.5)+f.Y;
            if(u>=0 && v>=0 && u<W-1 && v<W-1)a[y*W+x]=(a[y*W+x]+Pixel(b,u,v))/2;
        }
    }
    // Signed two-pixel gradients test ridge phase and direction after registration.
    internal static int GradientTiles(double[] a,double[] b,Result r){
        if(!r.Accepted)return 0;
        var w=Warp(b,r);
        try {
            int good=0;
            for(int k=0;k<16;k++){
                double aa=0,bb=0,ab=0;
                for(int y=2;y<22;y++)for(int x=2;x<22;x++){
                    int i=(r.Top+24*(k/4)+y)*W+r.Left+24*(k%4)+x;
                    double ax=a[i+2]-a[i-2],ay=a[i+2*W]-a[i-2*W];
                    double bx=w[i+2]-w[i-2],by=w[i+2*W]-w[i-2*W];
                    aa+=ax*ax+ay*ay;bb+=bx*bx+by*by;ab+=ax*bx+ay*by;
                }
                if(aa>14400 && bb>14400 && ab>0.50*Math.Sqrt(aa*bb))good++;
            }
            return good;
        } finally {Array.Clear(w);}
    }
    internal static bool Consistent(double[] a,double[] b){
        var r=Register(a,b);
        Console.WriteLine($"rigid={r.Rigid:F3} alignment={r.Score:F3} support={r.Support}/16 shift={r.Pose.X:F2},{r.Pose.Y:F2} angle={r.Pose.Angle:F2}");
        return r.Accepted;
    }
    internal static bool Test()=>RegistrationTests.Run();
}
