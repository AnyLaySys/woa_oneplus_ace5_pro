[CmdletBinding()]
param([switch]$MtpOnly)
$ErrorActionPreference = 'Stop'
$source = Join-Path $PSScriptRoot 'qcom_mtp.sys'
$target = "$env:SystemRoot\System32\drivers\qcom_mtp.sys"
$old = "$env:LOCALAPPDATA\AceMtp\Mtp.exe"
$task = Get-ScheduledTask -TaskName AceMtp -ErrorAction SilentlyContinue
if ($task -and $task.Actions.Execute -ne $old) { throw 'Unexpected AceMtp task action' }
if (!(Test-Path -LiteralPath $source)) { throw "Missing $source" }
if (Get-PnpDevice -PresentOnly | Where-Object InstanceId -Match '^USBFN\\|^URS\\VEN_HMRU&DEV_8750') {
    throw 'Disconnect the USB cable before installation.'
}
function Invoke-ServiceCommand {
    & sc.exe @args
    if ($LASTEXITCODE) { throw "sc.exe $args failed ($LASTEXITCODE)" }
}
$reboot = $false
if (!$MtpOnly) {
    foreach ($inf in 'qcom_ufx.inf','..\qcom-urs\qcom_urs.inf','qcom_ucm.inf') {
        $options = if ($inf -ne 'qcom_ufx.inf') { '/install' }
        pnputil.exe /add-driver "$PSScriptRoot\$inf" $options
        if ($LASTEXITCODE -eq 3010) { $reboot = $true }
        elseif ($LASTEXITCODE -notin 0,259) { throw "Driver update failed for $inf ($LASTEXITCODE)" }
    }
    reg.exe import "$PSScriptRoot\usbfn.reg"
    if ($LASTEXITCODE) { throw 'USB function configuration failed' }
}
$existing = Test-Path 'HKLM:\SYSTEM\CurrentControlSet\Services\qcom_mtp'
if ($existing) {
    & sc.exe stop qcom_mtp
    if ($LASTEXITCODE -notin 0,1062) { throw 'Cannot stop qcom_mtp' }
}
if ($task) {
    $running = Get-Process Mtp -ErrorAction SilentlyContinue | Where-Object Path -eq $old
    Stop-ScheduledTask -TaskName AceMtp
    foreach ($p in $running) { if (!$p.WaitForExit(5000)) { throw 'Mtp.exe still running' } }
}
try {
    Copy-Item -LiteralPath $source -Destination $target -Force
    if (!$existing) {
        Invoke-ServiceCommand create qcom_mtp type= kernel start= demand error= normal binPath= 'System32\drivers\qcom_mtp.sys'
    }
    Invoke-ServiceCommand start qcom_mtp
    Invoke-ServiceCommand config qcom_mtp start= auto
} catch {
    if ($task) { Start-ScheduledTask -TaskName AceMtp }
    throw
}
if ($task) { Unregister-ScheduledTask -TaskName AceMtp -Confirm:$false }
if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Force }
if ($reboot) { exit 3010 }
