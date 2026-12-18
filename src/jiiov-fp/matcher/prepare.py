"""Pin the Apache-2.0 SourceAFIS source and build only its raw-pixel API."""
from pathlib import Path
import subprocess, tempfile, shutil, sys
source = 'https://github.com/robertvazan/sourceafis-net.git'
rev = '2ca43a0a3f90985523d4b435fcc5dfff708202df'
dst = Path(__file__).resolve().parent/'upstream'
with tempfile.TemporaryDirectory() as tmp:
    repo = Path(sys.argv[1]) if len(sys.argv)>1 else Path(tmp)/'afis'
    if not repo.exists():
        subprocess.run(['git','clone','--depth','1','--branch','v3.14.0',source,str(repo)],check=True)
    if subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip()!=rev:
        raise ValueError('Unexpected upstream version')
    archive=Path(tmp)/'source.tar'
    subprocess.run(['git','archive','--format=tar','-o',str(archive),rev,'SourceAFIS','LICENSE','NOTICE'],cwd=repo,check=True)
    shutil.unpack_archive(archive,dst)
    p=dst/'SourceAFIS/FingerprintImage.cs'
    s=p.read_text(encoding='utf-8-sig').split('        /// <summary>\n        /// Decodes fingerprint image')[0]
    s='\n'.join(line for line in s.splitlines() if not line.startswith('using SixLabors.'))
    p.write_text('// Modified for JV0301: raw grayscale input only, no encoded image decoder.\n'+s+'\n    }\n}\n')
    p=dst/'SourceAFIS/SourceAFIS.csproj'
    p.write_text('''<!-- Modified for JV0301: target .NET 10, raw input only. -->
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework><Version>3.14.0</Version></PropertyGroup>
  <ItemGroup>
    <InternalsVisibleTo Include="JfpMatch" />
    <PackageReference Include="Dahomey.Cbor" Version="1.16.1" />
  </ItemGroup>
</Project>
''')
    tests=dst/'fixtures'
    tests.mkdir(exist_ok=True)
    for sample in ['probe','matching','nonmatching']:
        name=f'gray-{sample}.dat'
        (tests/name).write_bytes(subprocess.check_output(['git','show',f'{rev}:SourceAFIS.Tests/Resources/{name}'],cwd=repo))
    p=dst/'SourceAFIS/Engine/Configuration/Parameters.cs'
    s=p.read_text(encoding='utf-8-sig')
    s=s.replace('public const int InnerMaskBorderDistance = 14;', '''// Modified for JV0301: optional compact-sensor extraction only.
        [ThreadStatic] internal static bool CompactSensor;
        public static int InnerMaskBorderDistance => CompactSensor ? 9 : 14;''')
    s=s.replace('public const double MaskDisplacement = 10.06;', 'public static double MaskDisplacement => CompactSensor ? 7 : 10.06;')
    p.write_text(s)
