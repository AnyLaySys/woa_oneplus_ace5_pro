using System.Security.Cryptography;
using SourceAFIS;

static partial class Program {
    static bool tuned;
    static int recipe;
    // These are preprocessing scale hypotheses, not measured sensor DPI.
    static readonly int[] Scales=[500,450,400,550,475,425];
    static FingerprintTemplate Enhanced(double[] band,int mode,int sign){
        if(directional)band=SmoothRidges(band);
        var bytes=new byte[Side*Side];
        try {
            for(int y=0;y<Side;y++)for(int x=0;x<Side;x++){
                double mean=0,energy=0;
                int n=0;
                for(int j=Math.Max(y-9,0);j<=Math.Min(Side-1,y+9);j+=2)
                    for(int i=Math.Max(x-9,0);i<=Math.Min(Side-1,x+9);i+=2){
                        double a=band[j*Side+i];
                        mean+=a;energy+=a*a;n++;
                    }
                mean/=n;
                double deviation=Math.Sqrt(Math.Max(64,energy/n-mean*mean));
                double v=(band[y*Side+x]-mean)/deviation;
                bytes[y*Side+x]=(byte)Math.Clamp(128+(sign==0?-52:52)*v,0,255);
            }
            return new FingerprintTemplate(new FingerprintImage(Side,Side,bytes,
                new FingerprintImageOptions{Dpi=Scales[mode]}));
        } finally {CryptographicOperations.ZeroMemory(bytes);if(directional)Array.Clear(band);}
    }

    static int Tune(){
        string dest=Path.GetDirectoryName(Store)!;
        if(Directory.Exists(dest))throw new IOException("Tuned slot occupied");
        var samples=new List<(int press,double[] band)>();
        try{
            for(int i=1;i<=4;i++){
                Console.WriteLine($"press={i}/4");
                var frames=new List<double[]>();
                try{
                    Capture((_,b)=>frames.Add(b),batch:true);
                    if(frames.Count==2){
                        var reg=Alignment.Register(frames[0],frames[1]);
                        Console.WriteLine($"stable={reg.CanAverage} alignment={reg.Score:F3}");
                        if(!reg.CanAverage)continue;
                        Alignment.Average(frames[0],frames[1],reg);
                    }
                    if(frames.Count>0)samples.Add((i,(double[])frames[0].Clone()));
                } finally {foreach(var frame in frames) Array.Clear(frame);}
                if(i<4)Thread.Sleep(750);
            }
            enrollmentBand=null;
            var cache=new Dictionary<(double[],double[]),bool>();
            List<FingerprintTemplate> best=[];
            List<int> ids=[];
            int bestMode=0,bestSign=0;
            double bestWorst=-1, bestRank=-1;
            for(int mode=0;mode<Scales.Length;mode++)for(int sign=0;sign<2;sign++){
                var list=new List<FingerprintTemplate>();
                var bands=new Dictionary<FingerprintTemplate,double[]>();
                var presses=new Dictionary<FingerprintTemplate,int>();
                foreach(var (press,b) in samples){
                    var t=Enhanced(b,mode,sign);
                    if(t.Minutiae.Length<5 || !(new FingerprintMatcher(t).Match(t)>=Threshold))continue;
                    list.Add(t);bands[t]=b;presses[t]=press;
                }
                var (group,worst)=SelectBatch(list,directional?null:bands,presses,cache);
                if(directional && group.Count<2) Console.WriteLine($"noPair scale={Scales[mode]} sign={sign} usable={list.Count}");
                if(group.Count<2)continue;
                // Rank by cross-press reproducibility. Never use verify data here.
                var selected=group.Select(i=>list[i]).ToList();
                double total=0;
                foreach(var x in selected){
                    var m=new FingerprintMatcher(x);
                    total+=selected.Where(y=>x!=y).Max(y=>Math.Min(80,m.Match(y)));
                }
                double rank=total/group.Count+group.Count*6+Math.Min(40,worst)/2;
                Console.WriteLine($"trainingScale={Scales[mode]} sign={sign} count={group.Count} weakest={worst:F2}");
                if(rank>bestRank){
                    best=selected;ids=selected.Select(t=>presses[t]).ToList();
                    bestMode=mode;bestSign=sign;bestRank=rank;bestWorst=worst;
                }
            }
            if(best.Count<2){ Console.WriteLine("No stable group. Nothing saved.");return 3; }
            recipe=bestMode;polarity=bestSign;
            Console.WriteLine($"sourcePresses={string.Join(",",ids)} scale={Scales[recipe]} polarity={polarity}");
            return CommitBatch(dest,best,(Enumerable.Range(0,best.Count).ToList(),bestWorst));
        } finally {
            foreach(var item in samples)Array.Clear(item.band);
            if(enrollmentBand!=null)Array.Clear(enrollmentBand);
            enrollmentBand=null;variants=[];
        }
    }
}
