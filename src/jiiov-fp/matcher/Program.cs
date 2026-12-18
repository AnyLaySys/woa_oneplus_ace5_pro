using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Security.Cryptography;
using SourceAFIS;
using System.Runtime.Versioning;
[assembly:SupportedOSPlatform("windows")]

static partial class Program {
    const int W=168, N=W*W, Side=156;
    const double Threshold=Gallery.Threshold;
    static string Extras=>Store+".gallery";
    static string Store=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "HummerJfp","sourceafis-314-v1.dpapi");
    static readonly byte[] Context="JV0301-P4-3.14-v1"u8.ToArray();

    static bool trialActive;
    static int polarity=-1;
    static double[]? enrollmentBand;
    static FingerprintTemplate[] variants=[];
    static byte[] Seal(FingerprintTemplate tpl) {
        byte[] serialized=tpl.ToByteArray();
        byte[] data=new byte[serialized.Length+1];
        data[0]=(byte)((polarity==1?1:0)+(tuned?16+2*recipe:0));
        serialized.CopyTo(data,1);
        CryptographicOperations.ZeroMemory(serialized);
        try { return ProtectedData.Protect(data,Context,DataProtectionScope.CurrentUser); }
        finally { CryptographicOperations.ZeroMemory(data); }
    }
    static FingerprintTemplate Open(byte[] blob) {
        byte[] data=ProtectedData.Unprotect(blob,Context,DataProtectionScope.CurrentUser);
        try {
            if(data.Length<2 || (tuned ? data[0]<16 || data[0]>=16+2*Scales.Length : data[0]>1))
                throw new InvalidDataException();
            polarity=data[0]&1;
            recipe=tuned?(data[0]-16)/2:0;
            byte[] serialized=data[1..];
            try {return new FingerprintTemplate(serialized);}
            finally {CryptographicOperations.ZeroMemory(serialized);}
        }
        finally { CryptographicOperations.ZeroMemory(data); }
    }
    static bool Test() {
        FingerprintTemplate Fixture(string file,int w,int h) =>
            new(new FingerprintImage(w,h,File.ReadAllBytes(Path.Combine("fixtures","gray-"+file+".dat"))));
        if(!Alignment.Test())return false;
        var template=Fixture("probe",332,533);
        var cipher=Seal(template);
        var path=Path.Combine(Path.GetTempPath(),Path.GetRandomFileName());
        try {
            var g=new Gallery(path,cipher,Open(cipher));
            var genuine=Fixture("matching",320,407);
            var impostor=Fixture("nonmatching",333,435);
            if(g.Add(impostor) || File.Exists(path) || !g.Add(genuine)) return false;
            g=new Gallery(path,cipher,Open(cipher));
            var scores=g.Scores(genuine);
            if(g.Count!=2 || scores[1]<=scores[0] || g.Scores(impostor).Max()>=Threshold) return false;
            try {g.Add(genuine);return false;} catch(InvalidOperationException) {}
            try {new Gallery(path,Seal(template),template);return false;} catch(CryptographicException) {}
            string batch=path+".batch";
            try {
                var pressIds=new Dictionary<FingerprintTemplate,int>{{template,1},{genuine,1}};
            if(SelectBatch(new(){template,genuine},null,pressIds).Group.Count!=0)return false;
            pressIds[genuine]=2;
            if(SelectBatch(new(){template,genuine},null,pressIds).Group.Count!=2)return false;
            if(CommitBatch(batch,new(){template,impostor})!=3 || Directory.Exists(batch))return false;
                if(CommitBatch(batch,new(){template,genuine,impostor})!=0)return false;
                var slot=Path.Combine(batch,Path.GetFileName(Store));
                var loaded=File.ReadAllBytes(slot);
                if(new Gallery(slot+".gallery",loaded,Open(loaded)).Count!=2)return false;
            } finally {if(Directory.Exists(batch))Directory.Delete(batch,true);}
            var bad=File.ReadAllBytes(path);bad[bad.Length/2]^=1;File.WriteAllBytes(path,bad);
            try {new Gallery(path,cipher,template);return false;} catch(CryptographicException) {}
            Console.WriteLine("gallery=ok reload=ok duplicate=blocked foreign=blocked tamper=blocked");
        } finally {File.Delete(path);}
        var matcher=new FingerprintMatcher(Open(cipher));
        var same=matcher.Match(Fixture("matching",320,407));
        var other=matcher.Match(Fixture("nonmatching",333,435));
        cipher[cipher.Length/2]^=1;
        try { Open(cipher); return false; } catch(CryptographicException) {}
        Console.WriteLine($"SourceAFIS={FingerprintCompatibility.Version} same={same:F2} different={other:F2} DPAPI=ok tamper=rejected");
        return same>40 && other<20;
    }
    // Remove low-frequency shading, smooth single-pixel noise, and scale contrast.
    static FingerprintTemplate Extract(ushort[] raw) {

        var band=new double[Side*Side];
        try {

            for(int y=0;y<Side;y++) for(int x=0;x<Side;x++) {
                int pos=(y+6)*W+x+6;
                double inner=0,outer=0;
                for(int j=-6;j<=6;j++) for(int i=-6;i<=6;i++) {
                    var v=raw[pos+j*W+i];
                    outer+=v;
                    if(Math.Abs(i)<=1 && Math.Abs(j)<=1) inner+=v;
                }
                double b=inner/9-outer/169;
                band[y*Side+x]=b;

            }
            return FromBand(band);
        } finally { Array.Clear(band); }
    }
    static FingerprintTemplate FromBand(double[] band){
        var bytes=new byte[Side*Side];
        try {
            double sigma=Math.Sqrt(band.Sum(v=>v*v)/band.Length);
            if(sigma<6) throw new InvalidDataException("Insufficient contrast");
            if(enrollmentBand!=null && enrollmentBand!=band) band.CopyTo(enrollmentBand,0);
            if(tuned && polarity>=0){
                var t=Enhanced(band,recipe,polarity);
                variants=[t,t];
                return t;
            }
            for(int i=0;i<band.Length;i++)
                bytes[i]=(byte)Math.Clamp(128-48*band[i]/sigma,0,255);
            FingerprintTemplate Build() => new(new FingerprintImage(Side,Side,bytes,new FingerprintImageOptions {Dpi=500}));
            var first=Build();
            for(int i=0;i<bytes.Length;i++) bytes[i]=(byte)(255-bytes[i]);
            var second=Build();
            variants=[first,second];
            if(polarity<0) polarity=second.Minutiae.Length>first.Minutiae.Length?1:0;
            Console.WriteLine($"features={first.Minutiae.Length}/{second.Minutiae.Length} polarity={polarity}");
            return polarity==0?first:second;
        } finally {CryptographicOperations.ZeroMemory(bytes);}
    }
    static FingerprintTemplate Capture(Action<FingerprintTemplate[],double[]>? collect=null,bool batch=false) {
        string key="JfpProbe"+Guid.NewGuid().ToString("N");
        using var map=MemoryMappedFile.CreateNew(key,8+2*N);
        using var view=map.CreateViewAccessor();
        string key2="JfpProbe"+Guid.NewGuid().ToString("N");
        using var map2=MemoryMappedFile.CreateNew(key2,8+2*N);
        using var view2=map2.CreateViewAccessor();
        var pixels=new ushort[N];
        try {
            var start=new ProcessStartInfo(Path.Combine(Environment.SystemDirectory,@"WindowsPowerShell\v1.0\powershell.exe")){
                UseShellExecute=false, RedirectStandardOutput=true
            };
            start.Environment["JFP_PROBE_MAP"]=key;
            start.Environment.Remove("JFP_SECOND_MAP");
            if(collect!=null) start.Environment["JFP_SECOND_MAP"]=key2;
            start.ArgumentList.Add("-NoProfile");
            start.ArgumentList.Add("-NonInteractive");
            start.ArgumentList.Add("-Command");
            start.ArgumentList.Add("$ErrorActionPreference='Stop'; & ([scriptblock]::Create((Get-Content .\\ridge-check.ps1 -Raw))) -Calibration corrected -Finger -Extended");
            using var process=Process.Start(start)!;
            string log=process.StandardOutput.ReadToEnd();
            process.WaitForExit();
            Console.Write(log);
            string[] checks={"contactAfter=True","status=00000000 stage=6","rows=168","enable=2147483648","GPIO78 ctl=00000001 io=00000000"};
            int needed=collect==null?1:2;
            if((batch || retryTouch) && process.ExitCode!=0 && log.Contains("touchInterrupted=1") &&
               !log.Contains("status=") && log.Contains("DRV2 read=00000000") &&
               log.Contains("enable=2147483648") && log.Contains("GPIO78 ctl=00000001 io=00000000")){
                var before=System.Text.RegularExpressions.Regex.Match(log,@"brightnessBefore=(\d+) active=100");
                var after=System.Text.RegularExpressions.Regex.Match(log,@"brightnessAfter=(\d+)");
                if(before.Success && after.Success && before.Groups[1].Value==after.Groups[1].Value){
                    Console.WriteLine("Skipped interrupted press before transfer");
                    if(retryTouch)throw new LostContact();
                    return FingerprintTemplate.Empty;
                }
            }
            bool firstOnly=trialActive && needed==2 && process.ExitCode!=0 &&
                log.Contains("contactInterruptedSecond=1") &&
                log.IndexOf("contactAfter=True",StringComparison.Ordinal)>=0 &&
                log.IndexOf("contactAfter=True",StringComparison.Ordinal)<log.IndexOf("contactAfter=False",StringComparison.Ordinal) &&
                checks.Skip(1).All(item=>log.Split(item).Length==3) &&
                log.Contains("brightnessAfter=") && !log.Contains("qualitySkip=0");
            if((auditProbe || retryTouch) && !firstOnly && process.ExitCode!=0 && log.Contains("contactAfter=False")){
                int count=log.Split("status=").Length-1;
                var before=System.Text.RegularExpressions.Regex.Match(log,@"brightnessBefore=(\d+) active=100");
                if(count is 1 or 2 && before.Success &&
                    System.Text.RegularExpressions.Regex.IsMatch(log,@"brightnessAfter="+before.Groups[1].Value+@"\b") &&
                    checks.Skip(1).Concat(new[]{"release=00000000 reset=0 ctl=1 rail=0/1/0","restored=f stop=0 after=0 clockReleased=1"})
                        .All(key=>log.Split(key).Length==count+1))
                    throw new LostContact();
            }
            if(firstOnly){Console.WriteLine("First complete frame only");needed=1;}
            else if(process.ExitCode!=0 || checks.Any(item=>log.Split(item).Length!=needed+1))
                throw new InvalidDataException("Contact, quality or cleanup check failed");
            FingerprintTemplate? last=null;
            int frameIndex=-1;
            foreach(var v in needed==1?new[]{view}:new[]{view,view2}){
                ++frameIndex;
                if(needed==2 && log.Contains($"qualitySkip={frameIndex}") && v.ReadUInt32(0)==0) continue;
                if(v.ReadUInt32(0)!=0x3150464a || v.ReadUInt32(4)<12 || v.ReadArray(8,pixels,0,N)!=N)
                    throw new InvalidDataException("Invalid capture");
                if(collect!=null) enrollmentBand=new double[Side*Side];
                last=Extract(pixels);
                if(collect!=null) collect(variants,enrollmentBand!);
            }
            return last ?? FingerprintTemplate.Empty;
        } finally {
            Array.Clear(pixels);
            view.WriteArray(8,pixels,0,N);
            view.Write(0,0L);
            view2.WriteArray(8,pixels,0,N);
            view2.Write(0,0L);
        }
    }
    // Average only after registration, before computing the decision score.
    static FingerprintTemplate Probe(Gallery gallery) {
        var frames=new List<(FingerprintTemplate template,double[] band)>();
        try {
            Capture((t,b)=>frames.Add((t[polarity],b)));
            if(frames.Count==0)throw new InvalidDataException("No usable probe");
            var first=frames[0];
            if(frames.Count==1) return first.template;
            var r=Alignment.Register(first.band,frames[1].band);
            Console.WriteLine($"probeRigid={r.Rigid:F3} elastic={r.Score:F3} support={r.Support}/16");
            if(!r.CanAverage)throw new InvalidDataException("Motion or insufficient overlap");
            enrollmentBand=null;
            Alignment.Average(first.band,frames[1].band,r);
            var fused=FromBand(first.band);
            // Report the baseline, never choose a probe based on gallery score.
            if(first.template.Minutiae.Length>=5)
                Console.WriteLine($"baseline={gallery.Scores(first.template).Max():F2}");
            return fused;
        } finally {
            foreach(var f in frames)Array.Clear(f.band);
            if(enrollmentBand!=null)Array.Clear(enrollmentBand);
            enrollmentBand=null;
        }
    }
    static int Bootstrap() {
        string dest=Path.GetDirectoryName(Store)!;
        if(Directory.Exists(dest)) throw new IOException("Multi slot occupied");
        List<FingerprintTemplate>[] choices=[new(),new()];
        var bands=new Dictionary<FingerprintTemplate,double[]>();
        var presses=new Dictionary<FingerprintTemplate,int>();
        var cache=new Dictionary<(double[],double[]),bool>();
        var memory=new List<double[]>();
        try {
            for(int i=0;i<3;i++){
                Console.WriteLine($"press={i+1}/3");
                Capture((templates,band)=>{
                    memory.Add(band);
                    for(int k=0;k<choices.Length;k++){
                        var sample=templates[k];
                        double self=new FingerprintMatcher(sample).Match(sample);
                        if(sample.Minutiae.Length>=5 && self>=Threshold) {
                            choices[k].Add(sample);
                            bands[sample]=band;
                            presses[sample]=i+1;
                        }
                    }
                },batch:true);
                if(i<2) Thread.Sleep(1000);
            }
            var best=choices.Select((list,index)=>(Index:index,Templates:list,Selection:SelectBatch(list,bands,presses,cache)))
                .OrderByDescending(x=>x.Selection.Group.Count).ThenByDescending(x=>x.Selection.Strength).First();
            polarity=best.Index;
            for(int a=1;a<=2;a++) for(int b=a+1;b<=3;b++){
                var comparisons=new List<double>();
                foreach(var x in best.Templates.Where(t=>presses[t]==a))
                    foreach(var y in best.Templates.Where(t=>presses[t]==b))
                        comparisons.Add(Math.Min(new FingerprintMatcher(x).Match(y),new FingerprintMatcher(y).Match(x)));
                Console.WriteLine($"pressPair={a},{b} minima={string.Join(",",comparisons.Select(v=>v.ToString("F2")))}");
            }
            Console.WriteLine("sourcePresses="+string.Join(",",best.Selection.Group.Select(i=>presses[best.Templates[i]])));
            Console.WriteLine($"selectedPolarity={polarity}");
            return CommitBatch(dest,best.Templates,best.Selection);
        } finally {
            foreach(var values in memory)Array.Clear(values);
            if(enrollmentBand!=null)Array.Clear(enrollmentBand);
            enrollmentBand=null;
            variants=[];
        }
    }
    static (List<int> Group,double Strength) SelectBatch(List<FingerprintTemplate> candidates,
        Dictionary<FingerprintTemplate,double[]>? bands=null,Dictionary<FingerprintTemplate,int>? presses=null,Dictionary<(double[],double[]),bool>? cache=null) {
        int count=candidates.Count;
        var edges=new double[count,count];
        for(int i=0;i<count;i++){
            var matcher=new FingerprintMatcher(candidates[i]);
            for(int j=0;j<count;j++) if(i!=j) edges[i,j]=matcher.Match(candidates[j]);
        }
        var compatible=new bool[count,count];
        for(int i=1;i<count;i++) for(int j=0;j<i;j++){
            double v=Math.Min(edges[i,j],edges[j,i]);
            bool aligned=false;
            if(bands!=null){
                var key=(bands[candidates[i]],bands[candidates[j]]);
                if(cache==null || !cache.TryGetValue(key,out aligned)){
                    aligned=Alignment.Consistent(key.Item1,key.Item2);
                    if(cache!=null)cache[key]=aligned;
                }
            }
            bool ok=double.IsFinite(v) && (v>=Threshold || (!directional && aligned));
            compatible[i,j]=compatible[j,i]=ok;
            Console.WriteLine($"pair={j+1},{i+1} minimum={v:F2} consistent={ok}");
        }
        var group=new List<int>();
        double strongest=0;
        for(int mask=1;mask<(1<<count);mask++){
            var set=Enumerable.Range(0,count).Where(i=>(mask&(1<<i))!=0).ToList();
            if(set.Count<2 || set.Count>Gallery.Limit || set.Count<group.Count) continue;
            if(presses!=null && set.Select(i=>presses[candidates[i]]).Distinct().Count()<2)continue;
            if(!set.All(i=>set.All(j=>i==j || compatible[i,j])))continue;
            double worst=double.MaxValue;
            foreach(int i in set) foreach(int j in set) if(i!=j) worst=Math.Min(worst,edges[i,j]);
            if(set.Count>group.Count || worst>strongest){group=set;strongest=worst;}
        }
        return (group,strongest);
    }
    static int CommitBatch(string dest,List<FingerprintTemplate> candidates,
        (List<int> Group,double Strength)? selection=null) {
        var (group,strongest)=selection??SelectBatch(candidates);
        if(group.Count<2) {Console.WriteLine("No consistent pair. Nothing saved.");return 3;}
        string staging=dest+"."+Guid.NewGuid().ToString("N");
        Directory.CreateDirectory(staging);
        try {
            string primary=Path.Combine(staging,Path.GetFileName(Store));
            var data=Seal(candidates[group[0]]);
            File.WriteAllBytes(primary,data);
            var g=new Gallery(primary+".gallery",data,Open(data));
            foreach(int index in group.Skip(1))
                if(!g.AddBatchMember(candidates[index])) throw new InvalidDataException("Batch rejected");
            Directory.Move(staging,dest);
            Console.WriteLine($"enrolled={g.Count} weakestPair={strongest:F2}");
            return 0;
        } finally {
            if(Directory.Exists(staging)) Directory.Delete(staging,true);
        }
    }
    static int Main(string[] args) {
        try {
            string cmd=args.Length==1?args[0]:"";
            if(cmd=="test")return Test()?0:1;
            if(cmd is "texture-enroll" or "texture-status" or "texture-verify" or "texture-series")return Texture(cmd);
            if(cmd is "trial" or "audit") {
                SourceAFIS.Engine.Configuration.Parameters.CompactSensor=true;
                directional=true;
                using var trialGuard=new FileStream(Store+".lock",FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);
                trialActive=true;return SessionTrial(cmd=="audit");
            }
            directional=cmd.EndsWith("-ridge",StringComparison.Ordinal);
            SourceAFIS.Engine.Configuration.Parameters.CompactSensor=directional;
            tuned=directional || cmd.EndsWith("-tuned",StringComparison.Ordinal);
            bool thumb=cmd.EndsWith("-thumb",StringComparison.Ordinal);
            bool cross=cmd.EndsWith("-cross",StringComparison.Ordinal);
            bool multi=tuned || thumb || cross || cmd.EndsWith("-multi",StringComparison.Ordinal);
            if(multi) cmd=cmd[..^6];
            if(cmd is not ("erase" or "status" or "enroll" or "add" or "verify" or "extract"))return 2;
            Directory.CreateDirectory(Path.GetDirectoryName(Store)!);
            using var guard=new FileStream(Store+".lock",FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);
            if(multi){
                Store=Path.Combine(Path.GetDirectoryName(Store)!,directional?"ridge":tuned?"tuned":thumb?"thumb":cross?"cross":"multi",Path.GetFileName(Store));
                if(cmd=="enroll") return tuned?Tune():Bootstrap();
            }
            if(cmd=="erase"){
                File.Delete(Extras);File.Delete(Store);
                if(multi && Directory.Exists(Path.GetDirectoryName(Store)))Directory.Delete(Path.GetDirectoryName(Store)!);
                Console.WriteLine("Local test slot cleared");return 0;
            }
            if(cmd=="enroll" && (File.Exists(Store)||File.Exists(Extras))) throw new IOException("Slot occupied. No overwrite.");
            Gallery? gallery=null;
            if(cmd is "status" or "add" or "verify"){
                if(!File.Exists(Store)){
                    if(File.Exists(Extras))throw new InvalidDataException("Missing primary");
                    Console.WriteLine("empty");return cmd=="status"?0:1;
                }
                var anchor=File.ReadAllBytes(Store);
                gallery=new Gallery(Extras,anchor,Open(anchor));
                Console.WriteLine($"enrolled={gallery.Count} limit={Gallery.Limit}");
                if(cmd=="status")return 0;
                if(cmd=="add" && gallery.Count>=Gallery.Limit) throw new InvalidOperationException("Gallery full");
            }
            var sample=cmd=="verify" && multi ? Probe(gallery!) : Capture();
            var matcher=new FingerprintMatcher(sample);
            double self=matcher.Match(sample);
            Console.WriteLine($"minutiae={sample.Minutiae.Length} self={self:F2}");
            if(sample.Minutiae.Length<5 || !(self>=Threshold)) throw new InvalidDataException("Too few reliable features");
            if(cmd=="enroll"){
                var data=Seal(sample);
                if(!(matcher.Match(Open(data))>=Threshold)) throw new InvalidDataException("Template roundtrip failed");
                Directory.CreateDirectory(Path.GetDirectoryName(Store)!);
                var tmp=Store+Guid.NewGuid().ToString("N");
                try {File.WriteAllBytes(tmp,data);File.Move(tmp,Store);}
                finally {File.Delete(tmp);}
                Console.WriteLine("enrolled=1");
            } else if(gallery!=null){
                var scores=gallery.Scores(sample);
                double best=scores.Max();
                Console.WriteLine($"scores={string.Join(",",scores.Select(x=>x.ToString("F2")))} bestIndex={Array.IndexOf(scores,best)+1} score={best:F2} threshold={Threshold} match={best>=Threshold}");
                if(best<Threshold)return 3;
                if(cmd=="add"){
                    if(!gallery.Add(sample)) return 3;
                    Console.WriteLine($"enrolled={gallery.Count}");
                }
            }
            return 0;
        } catch(Exception ex){Console.Error.WriteLine($"{ex.GetType().Name}: {ex.Message}");return 1;}
    }
}
