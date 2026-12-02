param(
 [Parameter(Mandatory=$true)][string]$Recorder,
 [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$RecorderSha256,
 [Parameter(Mandatory=$true)][string]$ReleaseTool,
 [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ReleaseToolSha256,
 [Parameter(Mandatory=$true)][string]$LogDirectory,
 [ValidateRange(1,300)][int]$Seconds=60
)
$ErrorActionPreference='Stop'
if(Test-Path $LogDirectory){throw 'Test output directory exists'}
[IO.Directory]::CreateDirectory($LogDirectory)|Out-Null
$result=[ordered]@{Started=(Get-Date -Format o);Exit=$null;Error=$null;CleanupError=$null}
try {
 if((Get-FileHash $Recorder -Algorithm SHA256).Hash -ne $RecorderSha256){throw 'Recorder hash mismatch'}
 if(@(Get-Process -ErrorAction SilentlyContinue | Where-Object {$_.ProcessName -match '^(record[0-9]+|mf[0-9]+|native-preview|assist|qcom_cam_record)$'}).Count){throw 'Capture helper already active'}
 Start-Service FrameServer
 & $Recorder $LogDirectory av $Seconds *> (Join-Path $LogDirectory 'record.log')
 $result.Exit=$LASTEXITCODE
} catch {$result.Error=$_.Exception.Message} finally {
 try {& (Join-Path $PSScriptRoot 'camera-off.ps1') -ReleaseTool $ReleaseTool -ReleaseToolSha256 $ReleaseToolSha256 -LogDirectory $LogDirectory} catch {$result.CleanupError=$_.Exception.Message}
 $result.Finished=Get-Date -Format o
 $result | ConvertTo-Json | Set-Content (Join-Path $LogDirectory 'result.json') -Encoding UTF8
}
if($result.Error -or $result.CleanupError -or $result.Exit -ne 0){exit 1}
