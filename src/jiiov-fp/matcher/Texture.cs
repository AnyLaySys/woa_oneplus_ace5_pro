using System.Security.Cryptography;

static partial class Program {
    const int Block=12;
    // Low/mid-band AC basis only. These descriptors remain sensitive.
    static readonly double[][] Basis=(
        from u in Enumerable.Range(0,7)
        from v in Enumerable.Range(0,7)
        where u*u+v*v is >=1 and <=36
        select Enumerable.Range(0,Block*Block).Select(i=>
            Math.Cos(Math.PI*(i%Block+0.5)*u/Block)*Math.Cos(Math.PI*(i/Block+0.5)*v/Block)
            *Math.Sqrt((u==0?1:2)*(v==0?1:2))/Block).ToArray()).ToArray();
    static int DescriptorSize=>Basis.Length*(Side/Block)*(Side/Block);
    static void Transform(double[] band,Span<byte> data,bool encode){
        int pos=0;
        for(int y=0;y<Side;y+=Block)for(int x=0;x<Side;x+=Block)
            foreach(var basis in Basis){
                double c=0;
                if(encode){
                    for(int i=0;i<basis.Length;i++)c+=basis[i]*band[(y+i/Block)*Side+x+i%Block];
                    data[pos++]=(byte)Math.Clamp(128+Math.Round(c/4),0,255);
                }else{
                    c=4*(data[pos++]-128);
                    for(int i=0;i<basis.Length;i++)band[(y+i/Block)*Side+x+i%Block]+=basis[i]*c;
                }
            }
    }
    static byte[] BindTexture()=>SHA256.HashData([.."JV0301-5446-2048-DCT-v1"u8,
        ..SHA256.HashData(File.ReadAllBytes("jv5446-2048-v1.cal"))]);
    static byte[] UnlockTexture(byte[] cipher){
        var plain=ProtectedData.Unprotect(cipher,BindTexture(),DataProtectionScope.CurrentUser);
        if(plain.Length==3*DescriptorSize)return plain;
        Array.Clear(plain);
        throw new InvalidDataException("Template size");
    }
    static bool retryTouch;
    sealed class NoFrames : Exception {}
    static double[] TexturePress(){
        retryTouch=true;
        try{
            for(int i=0;;i++){
                try{return PressBand();}
                catch(LostContact) when(i<2){
                    Console.WriteLine("retryTouch=1");
                    Thread.Sleep(1200);
                }
            }
        }finally{retryTouch=false;}
    }
    static int Texture(string cmd){
        var folder=Path.Combine(Path.GetDirectoryName(Store)!,"texture-v1");
        string path=Path.Combine(folder,"bank.dpapi");
        Directory.CreateDirectory(folder);
        using var guard=new FileStream(Store+".lock",FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);
        bool enroll=cmd=="texture-enroll";
        if(enroll && File.Exists(path))throw new IOException("Slot occupied");
        var plain=enroll?new byte[3*DescriptorSize]:UnlockTexture(File.ReadAllBytes(path));
        var refs=new List<double[]>();
        try{
            for(int i=0;i<3;i++){
                var part=plain.AsSpan(i*DescriptorSize,DescriptorSize);
                if(enroll){
                    Console.WriteLine($"enrollPress={i+1}/3");
                    var b=TexturePress();
                    try{Transform(b,part,true);}finally{Array.Clear(b);}
                    Thread.Sleep(900);
                }
                var reference=new double[Side*Side];
                refs.Add(reference);
                Transform(reference,part,false);
            }
            if(enroll){
                for(int i=0;i<3;i++)for(int j=i+1;j<3;j++){
                    var r=Alignment.Register(refs[i],refs[j],true);
                    Console.WriteLine($"pair={i},{j} score={r.Score:F3} angle={r.Pose.Angle}");
                    if(!r.Accepted || Alignment.GradientTiles(refs[i],refs[j],r)<12)
                        throw new InvalidDataException("Inconsistent enrollment");
                }
                var cipher=ProtectedData.Protect(plain,BindTexture(),DataProtectionScope.CurrentUser);
                string tmp=path+Guid.NewGuid().ToString("N");
                try{
                    File.WriteAllBytes(tmp,cipher);
                    var restored=UnlockTexture(File.ReadAllBytes(tmp));
                    try{if(!CryptographicOperations.FixedTimeEquals(plain,restored))throw new CryptographicException();}
                    finally{Array.Clear(restored);}
                    File.Move(tmp,path);
                }finally{File.Delete(tmp);}
                Console.WriteLine("encrypted=3 roundtrip=ok");
                return 0;
            }
            Console.WriteLine("reload=ok");
            if(cmd=="texture-status")return 0;
            int count=cmd=="texture-series"?4:1,accepted=0,consensus=0,failed=0;
            for(int i=0;i<count;i++){
                Console.WriteLine($"probe={i+1}/{count}");
                double[] probe;
                try{probe=TexturePress();}
                catch(NoFrames){failed++;Console.WriteLine("captureFailed=quality");continue;}
                try{
                    int votes=0;
                    var candidates=new List<(int index,Alignment.Result registration)>();
                    int index=0;
                    foreach(var reference in refs){
                        var r=Alignment.Register(reference,probe,true);
                        int tiles=Alignment.GradientTiles(reference,probe,r);
                        Console.WriteLine($"correlation={r.Score:F3} angle={r.Pose.Angle} support={r.Support} gradients={tiles}");
                        if(r.Accepted && r.Score>=0.75 && r.Support>=15 && tiles>=12)votes++;
                        if(r.Accepted && r.Support>=15 && tiles>=14)
                            candidates.Add((index,r));
                        index++;
                    }
                    bool agrees=false;
                    for(int j=0;j<candidates.Count;j++)for(int k=0;k<j;k++){
                        var a=candidates[k];var b=candidates[j];
                        var link=Alignment.Register(refs[a.index],refs[b.index],true);
                        if(!link.Accepted)continue;
                        var q=b.registration.Pose;var p=a.registration.Pose;
                        double dx=p.X-(q.X+q.C*link.Pose.X-q.S*link.Pose.Y);
                        double dy=p.Y-(q.Y+q.S*link.Pose.X+q.C*link.Pose.Y);
                        double da=Math.Abs(p.Angle-q.Angle-link.Pose.Angle);
                        Console.WriteLine($"closure={Math.Sqrt(dx*dx+dy*dy):F2} degrees={da:F2}");
                        if(da<=3 && dx*dx+dy*dy<=16)agrees=true;
                    }
                    if(agrees)consensus++;
                    Console.WriteLine($"consensus={agrees}");
                    if(votes>=2)accepted++;
                    Console.WriteLine($"votes={votes} texture={votes>=2}");
                }finally{Array.Clear(probe);}
                if(i+1<count)Thread.Sleep(900);
            }
            Console.WriteLine($"accepted={accepted}/{count-failed} consensus={consensus}/{count-failed} captureFailures={failed}");
            return failed>0?1:accepted==count?0:3;
        }finally{
            Array.Clear(plain);
            foreach(var a in refs)Array.Clear(a);
        }
    }
}
