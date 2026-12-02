param([Parameter(Mandatory=$true)][string]$Backup)
$ErrorActionPreference='Stop'
$b=Get-Content $Backup -Raw|ConvertFrom-Json
if([Security.Principal.WindowsIdentity]::GetCurrent().User.Value -ne $b.UserSid){throw 'Backup belongs to a different user'}
if((Get-Service FrameServer).Status -ne 'Stopped'){throw 'Close camera clients before restoring the encoder preference'}
if((Get-ItemProperty $b.Key).$($b.Name) -ne $b.Selected){throw 'Encoder preference was changed after this repair'}
if($b.UpdateNewUsers -and (Get-ItemProperty $b.Component).StubPath -ne $b.NewStubPath){throw 'Encoder setup entry was changed after this repair'}
if($b.Previous){Set-ItemProperty $b.Key -Name $b.Name -Value $b.Previous}else{Remove-ItemProperty $b.Key -Name $b.Name}
if($b.UpdateNewUsers){Set-ItemProperty $b.Component -Name StubPath -Value $b.PreviousStubPath;Set-ItemProperty $b.Component -Name Version -Value $b.PreviousVersion}
