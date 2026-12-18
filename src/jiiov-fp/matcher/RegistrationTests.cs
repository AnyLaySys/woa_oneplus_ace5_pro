static class RegistrationTests {
    const int W=156;
    static double Pattern(double x,double y) =>
        28*Math.Cos(0.66*x+0.005*y*y+1.8*Math.Sin(x/21+y/14))+
        14*Math.Sin(0.55*y-0.21*x+0.004*x*x)+10*Math.Cos(0.4*x+0.49*y);
    public static bool Run(){
        var rng=new Random(208);
        var a=new double[W*W];var b=new double[W*W];var noise=new double[W*W];
        for(int i=0;i<a.Length;i++){
            a[i]=Pattern(i%W-77.5,i/W-77.5);
            noise[i]=rng.Next(-50,51);
        }
        foreach(var (x,y,d,e) in new[]{(8.0,4.0,0.0,0.0),(-20.75,33.5,-0.25,1.0),(-34.0,-2.5,-3.0,1.25),(22.5,-11.25,20.5,0.0),
            (-12.5,7.25,-9.5,2.0),(0.5,0.25,1.5,0.7),(8.0,-6.0,45.0,1.0),(-10.0,5.0,-44.5,1.5)}){
            var (sn,cs)=Math.SinCos(d*Math.PI/180);
            for(int i=0;i<a.Length;i++){
                double u=i%W-77.5-x,v=i/W-77.5-y;
                double xx=cs*u+sn*v,yy=cs*v-sn*u;
                b[i]=Pattern(xx+e*Math.Sin(yy/18),yy+e*Math.Cos(xx/21))+rng.Next(-4,5);
            }
            var r=Alignment.Register(a,b,true);
            if(Alignment.GradientTiles(a,b,r)<12)return false;
            Console.WriteLine($"expected={x},{y},{d} deformation={e} recovered={r.Pose.X},{r.Pose.Y},{r.Pose.Angle} rigid={r.Rigid:F3} score={r.Score:F3} blocks={r.Support}");
            if(!r.Accepted || Math.Abs(r.Pose.X-x)>2 || Math.Abs(r.Pose.Y-y)>2 ||
               Math.Abs(r.Pose.Angle-d)>3 || (e==2 && r.Score<r.Rigid+0.05))return false;
            if(e==0.7)Alignment.Average((double[])a.Clone(),b,r);
        }
        return !Alignment.Register(a,noise,true).Accepted && !Alignment.Consistent(a,noise) && !Alignment.Consistent(a,new double[W*W]);
    }
}
