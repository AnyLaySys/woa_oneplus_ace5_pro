param(
 [Parameter(Mandatory=$true)][string]$LogDirectory,
 [switch]$ForNewUsers
)
$ErrorActionPreference='Stop'
if([Security.Principal.WindowsIdentity]::GetCurrent().IsSystem){throw 'Run as the camera user'}
if((Get-Service FrameServer).Status -ne 'Stopped'){throw 'Close camera clients before changing the encoder preference'}
if(Test-Path $LogDirectory){throw 'Backup directory already exists'}
$cls='{6CA50344-051A-4DED-9779-A43305165E35}'
$iris='{A9D65645-996B-4AF7-8E31-6E1DCD74A529}'
$key='HKCU:\SOFTWARE\Classes\MediaFoundation\Transforms\PreferredByOutputType'
$name='{34363248-0000-0010-8000-00AA00389B71}'
$component='HKLM:\SOFTWARE\Microsoft\Active Setup\Installed Components\'+$iris
$dll=(Get-ItemProperty ('HKLM:\SOFTWARE\Classes\CLSID\'+$cls+'\InprocServer32')).'(default)'
if((Get-AuthenticodeSignature $dll).Status -ne 'Valid'){throw 'Microsoft H264 encoder signature is invalid'}
$previous=if(Test-Path $key){(Get-ItemProperty $key).$name}else{$null}
if($previous -and $previous -ne $iris -and $previous -ne $cls){throw 'A different user encoder preference already exists'}
$system=$null
if($ForNewUsers){
 $principal=[Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
 if(!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){throw 'Updating new-user defaults requires an elevated process'}
 $system=Get-ItemProperty $component
 if($system.StubPath -notmatch 'PreferredByOutputType' -or $system.StubPath -notmatch '34363248'){throw 'Unexpected encoder setup entry'}
}
[IO.Directory]::CreateDirectory($LogDirectory)|Out-Null
$stub='"'+(Join-Path $env:WINDIR 'System32\reg.exe')+'" add HKCU\Software\Classes\MediaFoundation\Transforms\PreferredByOutputType /v '+$name+' /t REG_SZ /d '+$cls+' /f'
$backup=[ordered]@{Time=(Get-Date -Format o);UserSid=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value;Key=$key;Name=$name;Previous=$previous;Selected=$cls;Dll=$dll;DllSha256=(Get-FileHash $dll -Algorithm SHA256).Hash;Component=$component;UpdateNewUsers=[bool]$ForNewUsers;PreviousVersion=if($system){$system.Version}else{$null};PreviousStubPath=if($system){$system.StubPath}else{$null};NewStubPath=$stub}
$backup|ConvertTo-Json|Set-Content (Join-Path $LogDirectory 'backup.json') -Encoding UTF8
New-Item $key -Force|Out-Null
New-ItemProperty $key -Name $name -Value $cls -PropertyType String -Force|Out-Null
if($ForNewUsers){Set-ItemProperty $component -Name StubPath -Value $stub;Set-ItemProperty $component -Name Version -Value '1,0,0,1'}
if((Get-ItemProperty $key).$name -ne $cls){throw 'Encoder preference verification failed'}
[ordered]@{Time=(Get-Date -Format o);Selected=$cls;UpdatedNewUsers=[bool]$ForNewUsers}|ConvertTo-Json|Set-Content (Join-Path $LogDirectory 'result.json') -Encoding UTF8
