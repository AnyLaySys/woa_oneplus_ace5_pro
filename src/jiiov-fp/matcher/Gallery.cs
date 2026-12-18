using SourceAFIS;
using System.Security.Cryptography;
using System.Buffers.Binary;

// The original encrypted slot remains byte-identical. Bind additions to its
// ciphertext so they cannot silently follow an erased/replaced enrollment.
sealed class Gallery {
    public const int Limit=5;
    public const double Threshold=40;
    readonly string path;
    readonly byte[] entropy;
    readonly List<FingerprintTemplate> items=new();
    public int Count=>items.Count;
    public Gallery(string extras,byte[] primary,FingerprintTemplate anchor) {
        path=extras;
        entropy=SHA256.HashData(primary);
        items.Add(anchor);
        if(File.Exists(path)) items.AddRange(Decode(File.ReadAllBytes(path)));
    }
    static byte[] Pack(IEnumerable<FingerprintTemplate> items,byte[] entropy){
        using var ms=new MemoryStream();
        try {
            using var w=new BinaryWriter(ms,System.Text.Encoding.UTF8,true);
            w.Write(0x3246504A);
            foreach(var t in items) {
                var data=t.ToByteArray();
                try {w.Write(data.Length);w.Write(data);}
                finally {CryptographicOperations.ZeroMemory(data);}
            }
            w.Flush();
            var plain=ms.ToArray();
            try {return ProtectedData.Protect(plain,entropy,DataProtectionScope.CurrentUser);}
            finally {CryptographicOperations.ZeroMemory(plain);}
        } finally {CryptographicOperations.ZeroMemory(ms.GetBuffer());}
    }
    List<FingerprintTemplate> Decode(byte[] blob){
        var plain=ProtectedData.Unprotect(blob,entropy,DataProtectionScope.CurrentUser);
        try {
            var result=new List<FingerprintTemplate>();
            var span=plain.AsSpan();
            if(span.Length<8 || BinaryPrimitives.ReadInt32LittleEndian(span)!=0x3246504A)
                throw new InvalidDataException("Gallery format");
            span=span[4..];
            while(!span.IsEmpty) {
                if(result.Count>=Limit-1 || span.Length<4) throw new InvalidDataException("Gallery bounds");
                int len=BinaryPrimitives.ReadInt32LittleEndian(span);
                span=span[4..];
                if(len<1 || len>span.Length || len>65536) throw new InvalidDataException("Template size");
                byte[] data=span[..len].ToArray();
                try { result.Add(new FingerprintTemplate(data)); }
                finally { CryptographicOperations.ZeroMemory(data); }
                span=span[len..];
            }
            return result;
        } finally {CryptographicOperations.ZeroMemory(plain);}
    }
    public double[] Scores(FingerprintTemplate probe) {
        var matcher=new FingerprintMatcher(probe);
        var scores=items.Select(matcher.Match).ToArray();
        if(scores.Any(s=>!double.IsFinite(s))) throw new InvalidDataException("Invalid comparison");
        return scores;
    }
    public bool Add(FingerprintTemplate sample) => Append(sample,false);
    // Only called for a new, isolated slot after batch consistency checks.
    internal bool AddBatchMember(FingerprintTemplate sample) => Append(sample,true);
    bool Append(FingerprintTemplate sample,bool batch) {
        if(Count>=Limit) throw new InvalidOperationException("Gallery full");
        if(sample.Minutiae.Length<5 || !(new FingerprintMatcher(sample).Match(sample)>=Threshold)
            || (!batch && Scores(sample).Max()<Threshold)) return false;
        var data=sample.ToByteArray();
        try {
            foreach(var t in items) {
                var old=t.ToByteArray();
                try {if(data.AsSpan().SequenceEqual(old)) throw new InvalidOperationException("Exact duplicate");}
                finally {CryptographicOperations.ZeroMemory(old);}
            }
        } finally {CryptographicOperations.ZeroMemory(data);}
        var blob=Pack(items.Skip(1).Append(sample),entropy);
        var check=Decode(blob);
        if(check.Count!=Count || !(new FingerprintMatcher(sample).Match(check[^1])>=Threshold))
            throw new InvalidDataException("Gallery roundtrip failed");
        var tmp=path+Guid.NewGuid().ToString("N");
        try {
            using(var f=new FileStream(tmp,FileMode.CreateNew,FileAccess.Write,FileShare.None)){
                f.Write(blob);f.Flush(true);
            }
            File.Move(tmp,path,Count>1);
        } finally { File.Delete(tmp); }
        items.Add(sample);
        return true;
    }
}
