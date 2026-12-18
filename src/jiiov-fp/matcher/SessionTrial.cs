using SourceAFIS;
static partial class Program {
    sealed class LostContact : Exception {}
    static bool auditProbe;
    // Test-only: no persistent reference, candidate is never blended with enrollment.
    static double[] PressBand(){
        var frames=new List<double[]>();
        try {
            Capture((_,band)=>frames.Add(band));
            if(frames.Count==0)throw new NoFrames();
            if(frames.Count==2) {
                var reg=Alignment.Register(frames[0],frames[1]);
                if(!reg.CanAverage)throw new InvalidDataException("Motion in press");
                Alignment.Average(frames[0],frames[1],reg);
            }
            return (double[])frames[0].Clone();
        } finally {
            foreach(var f in frames)Array.Clear(f);
            if(enrollmentBand!=null) Array.Clear(enrollmentBand);
            enrollmentBand=null;
        }
    }
    static int SessionTrial(bool audit){
        var train=new List<double[]>();
        var work=new List<double[]>();
        try {
            for(int i=0;i<3;i++) {
                Console.WriteLine($"press={i+1}/{(audit?11:4)} train");
                train.Add(PressBand());
                Thread.Sleep(750);
            }
            // Minimize total displacement by using the best connected reference.
            var pairs=new List<(int a,int b,Alignment.Result r)>();
            for(int i=0;i<3;i++) for(int j=0;j<3;j++) if(i!=j)
                pairs.Add((i,j,Alignment.Register(train[i],train[j],audit)));
            int anchor=pairs.GroupBy(z=>z.a).OrderByDescending(g=>g.Count(z=>z.r.Accepted))
                .ThenByDescending(g=>g.Sum(z=>z.r.Score)).First().Key;
            work.Add(train[anchor]);
            foreach(var z in pairs.Where(z=>z.a==anchor && z.r.Accepted))
                work.Add(Alignment.Warp(train[z.b],z.r));
            if(work.Count<2)throw new InvalidDataException("Insufficient aligned enrollment data");
            FingerprintTemplate[] bank=[];
            var recipes=new List<(double mean,int mode,int sign,FingerprintTemplate[] bank)>();
            double strength=-1;
            for(int mode=0;mode<Scales.Length;mode++) for(int sign=0;sign<2;sign++){
                var group=work.Select(b=>Enhanced(b,mode,sign)).Where(t=>t.Minutiae.Length>=5 &&
                    new FingerprintMatcher(t).Match(t)>=Threshold).ToArray();
                if(group.Length<2)continue;
                double mean=group.Average(t=>group.Where(other=>t!=other).Average(other=>
                    Math.Min(100,new FingerprintMatcher(t).Match(other))));
                recipes.Add((mean,mode,sign,group));
                if(mean>strength){bank=group;recipe=mode;polarity=sign;strength=mean;}
            }
            if(bank.Length<2) throw new InvalidDataException("No stable extraction");
            Console.WriteLine($"trainingScore={strength:F2} templates={bank.Length} scale={Scales[recipe]} polarity={polarity}");
            if(audit) {
                var selected=recipes.OrderByDescending(x=>x.mean).Take(3).ToArray();
                int genuine=0, impostor=0, baseline=0, falseBaseline=0;
                int sameTexture=0,falseTexture=0,missed=0;
                auditProbe=true;
                for(int i=0;i<8;i++){
                    if(i==4){
                        Console.WriteLine("switchFinger waiting");
                        var timer=System.Diagnostics.Stopwatch.StartNew();
                        while(!File.Exists("audit.continue")){
                            if(timer.Elapsed.TotalMinutes>4)throw new TimeoutException();
                            Thread.Sleep(300);
                        }
                        File.Delete("audit.continue");
                    }
                    Thread.Sleep(1000);
                    Console.WriteLine($"press={4+i}/11 holdout");
                    double[] sample;
                    try {sample=PressBand();}
                    catch(LostContact){
                        missed++;
                        Console.WriteLine($"captureFailed={i+4}");
                        continue;
                    }
                    try {
                        var regs=train.Select(b=>Alignment.Register(b,sample,true)).ToArray();
                        var reg=regs[anchor];
                        int votes=regs.Count(z=>z.Accepted);
                        double[] results=new double[selected.Length];
                        if(reg.Accepted){
                            var warped=Alignment.Warp(sample,reg);
                            try{
                                for(int j=0;j<selected.Length;j++){
                                    var cfg=selected[j];
                                    var candidate=Enhanced(warped,cfg.mode,cfg.sign);
                                    var finder=new FingerprintMatcher(candidate);
                                    if(candidate.Minutiae.Length>=5 && finder.Match(candidate)>=Threshold)
                                        results[j]=cfg.bank.Max(finder.Match);
                                }
                            } finally {Array.Clear(warped);}
                        }
                        // Experimental independent texture classifier, never a SourceAFIS score.
                        var tiles=regs.Select((z,k)=>Alignment.GradientTiles(train[k],sample,z)).ToArray();
                        int strong=regs.Where((z,k)=>z.Accepted && z.Score>=0.75 && z.Support>=15 && tiles[k]>=12).Count();
                        bool texture=strong>=2;
                        Console.WriteLine($"gradientTiles={string.Join(",",tiles)} angle={reg.Pose.Angle} strong={strong}");
                        if(texture){if(i<4)sameTexture++;else falseTexture++;}
                        Console.WriteLine($"texture={texture} minimum={regs.Min(z=>z.Score):F3} tiles={regs.Min(z=>z.Support)}");
                        bool original=results[0]>=Threshold;
                        bool accept=votes>=2 && results.Max()>=Threshold;
                        if(i<4){if(accept)genuine++;if(original)baseline++;}
                        else {if(accept)impostor++;if(original)falseBaseline++;}
                        Console.WriteLine($"votes={votes} elastic={reg.Score:F3} scores={string.Join(",",results.Select(x=>x.ToString("F2")))} baseline={original} match={accept}");
                    } finally {Array.Clear(sample);}
                }
                Console.WriteLine($"baseline={baseline}/4 falseAccept={falseBaseline}/4 auditSame={genuine}/4 auditFalseAccept={impostor}/4");
                Console.WriteLine($"captureFailures={missed} textureSame={sameTexture} textureFalseAccept={falseTexture}");
                return missed==0 && genuine==4 && impostor==0?0:3;
            }
            Console.WriteLine("press=4/4 holdout");
            var probe=PressBand();
            work.Add(probe);
            var r=Alignment.Register(train[anchor],probe);
            Console.WriteLine($"crossRigid={r.Rigid:F3} elastic={r.Score:F3} support={r.Support}");
            if(!r.Accepted) throw new InvalidDataException("Insufficient cross-press overlap");
            var aligned=Alignment.Warp(probe,r);
            work.Add(aligned);
            var t=Enhanced(aligned,recipe,polarity);
            var matcher=new FingerprintMatcher(t);
            if(t.Minutiae.Length<5 || !(matcher.Match(t)>=Threshold))throw new InvalidDataException("Insufficient probe features");
            double[] scores=bank.Select(matcher.Match).ToArray();
            double best=scores.Max();
            Console.WriteLine($"scores={string.Join(",",scores.Select(s=>s.ToString("F2")))} score={best:F2} threshold={Threshold} match={best>=Threshold}");
            return best>=Threshold?0:3;
        } finally {
            foreach(var b in train)Array.Clear(b);
            foreach(var b in work)Array.Clear(b);
            variants=[];
        }
    }
}
