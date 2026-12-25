"""Generate a separate ACPI-only WBF driver package from a stamped WDK build."""
import argparse
from pathlib import Path
import shutil
ap=argparse.ArgumentParser()
ap.add_argument('driver',type=Path)
ap.add_argument('plugins',type=Path)
ap.add_argument('dest',type=Path)
ap.add_argument('--system-sensor',action='store_true',help='Generate submission INF for Hello certification')
args=ap.parse_args()
if args.dest.resolve()!=args.driver.resolve():
    args.dest.mkdir()
    shutil.copy2(args.driver/'jiiov_fp.sys',args.dest)
for name in ['JfpPanel.dll','JfpEngine.dll']:
    shutil.copy2(args.plugins/name,args.dest/name)
s=(args.driver/'jiiov_fp.inf').read_text()
assert 'CopyFiles=DriverCopy' in s and 'AddReg=Hardware' in s
s=s.replace('DriverCopy=13','DriverCopy=13\nBioPlugins=11,WinBioPlugIns')
s=s.replace('jiiov_fp.sys=1','jiiov_fp.sys=1\nJfpPanel.dll=1\nJfpEngine.dll=1')
s=s.replace('CopyFiles=DriverCopy','CopyFiles=DriverCopy,BioPlugins\n\n[BioPlugins]\nJfpPanel.dll\nJfpEngine.dll')
s=s.replace('AddReg=Hardware','AddReg=Hardware,WbfAdapters,WbfDatabase')
s+=r'''
[WbfAdapters]
HKR,,Exclusive,0x10001,1
HKR,,Security,,"D:P(A;;GA;;;SY)(A;;GA;;;BA)"
HKR,WinBio\Configurations,DefaultConfiguration,,"0"
HKR,WinBio\Configurations\0,SensorMode,0x10001,1
HKR,WinBio\Configurations\0,SystemSensor,0x10001,@SYSTEM@
HKR,WinBio\Configurations\0,SensorAdapterBinary,,"JfpPanel.dll"
HKR,WinBio\Configurations\0,EngineAdapterBinary,,"JfpEngine.dll"
HKR,WinBio\Configurations\0,StorageAdapterBinary,,"WinBioStorageAdapter.dll"
HKR,WinBio\Configurations\0,DatabaseId,,"198D7D43-0660-4FBC-B579-8C2D88D937AE"

[WbfDatabase]
HKLM,@DB@,BiometricType,0x10001,8
HKLM,@DB@,Attributes,0x10001,1
HKLM,@DB@,Format,,"F9873D13-327F-4851-83CD-566893EA0475"
HKLM,@DB@,InitialSize,0x10001,32
HKLM,@DB@,AutoCreate,0x10001,1
HKLM,@DB@,AutoName,0x10001,1
HKLM,@DB@,FilePath,,""
HKLM,@DB@,ConnectionString,,""

[SignatureAttributes]
JfpPanel.dll=SignatureAttributes.WindowsHello
JfpEngine.dll=SignatureAttributes.WindowsHello

[SignatureAttributes.WindowsHello]
WindowsHello=true
'''
s=s.replace('@SYSTEM@',str(int(args.system_sensor))).replace('@DB@',r'System\CurrentControlSet\Services\WbioSrvc\Databases\{198D7D43-0660-4FBC-B579-8C2D88D937AE}')
(args.dest/'jiiov_fp.inf').write_bytes(s.replace('\n','\r\n').encode('ascii'))
