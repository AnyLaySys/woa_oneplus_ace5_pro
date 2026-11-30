param([Parameter(Mandatory=$true)][string]$Package)
$ErrorActionPreference='Stop'
$inf=Join-Path $Package 'qcom_npu.inf'
$computeInf=Join-Path $Package 'qcom_npu_mcdm.inf'
foreach($name in @('qcom_npu.inf','qcom_npu.sys','qcom_npu.cat','CDSP\cdsp.mdt','CDSP\cdsp_dtb.mdt')) {
    if(-not (Test-Path (Join-Path $Package $name))) { throw "Missing package file: $name" }
}
$compute=@(Get-PnpDevice -PresentOnly -Class ComputeAccelerator -ErrorAction SilentlyContinue | Where-Object InstanceId -like 'QCOM\NPU8750\*')
if($compute.Count -gt 1) { throw 'Multiple Qualcomm NPU compute devices exist.' }
if(Test-Path $computeInf) {
    foreach($name in @('qcom_npu_mcdm.sys','qcom_npu_mcdm.cat','qcom_npu_ep.dll')) {
        if(-not(Test-Path (Join-Path $Package $name))) { throw "Missing package file: $name" }
    }
    foreach($device in $compute) {
        if([uint32]$device.Problem -ne 22) {
            & pnputil /disable-device $device.InstanceId
            if($LASTEXITCODE -notin @(0,3010)) { Disable-PnpDevice -InstanceId $device.InstanceId -Confirm:$false }
        }
    }
    & pnputil /add-driver $computeInf /install
    if($LASTEXITCODE -notin @(0,3010)) { throw 'Cannot install the NPU compute miniport.' }
}
& pnputil /add-driver $inf /install
if($LASTEXITCODE -notin @(0,3010)) { throw "PnPUtil failed: $LASTEXITCODE" }
$sourceHash=(Get-FileHash (Join-Path $Package 'qcom_npu.sys') -Algorithm SHA256).Hash
$drivers=@(Get-ChildItem "$env:SystemRoot\System32\DriverStore\FileRepository\qcom_npu.inf_arm64_*\qcom_npu.sys" |
    Where-Object { (Get-FileHash $_.FullName -Algorithm SHA256).Hash -eq $sourceHash })
if($drivers.Count -ne 1) { throw 'Cannot identify the exact staged NPU package.' }
$binary=$drivers[0].FullName
if(Test-Path $computeInf) {
    $transport=@(Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'ACPI\HMRN8750\*')
    if($transport.Count -ne 1) { throw 'The NPU ACPI transport must be present before installing the compute adapter.' }
    & pnputil /restart-device $transport[0].InstanceId
    if($LASTEXITCODE -notin @(0,3010)) { throw 'Cannot restart the updated NPU transport.' }
    for($attempt=0;$attempt -lt 20;$attempt++) {
        $compute=@(Get-PnpDevice -PresentOnly -Class ComputeAccelerator -ErrorAction SilentlyContinue | Where-Object InstanceId -like 'QCOM\NPU8750\*')
        if($compute.Count) { break }
        Start-Sleep -Milliseconds 250
    }
    if($compute.Count -ne 1) { throw 'Cannot identify the installed NPU compute adapter.' }
    & pnputil /enable-device $compute[0].InstanceId
    if($LASTEXITCODE -notin @(0,3010)) { Enable-PnpDevice -InstanceId $compute[0].InstanceId -Confirm:$false }
    $code=[uint32](Get-PnpDevice -InstanceId $compute[0].InstanceId).Problem
    if($code) { throw "NPU compute adapter did not start: PnP problem $code" }
}
$backend=Join-Path (Split-Path $binary) 'GGML\qcom_npu_ggml.dll'
if(Test-Path $backend) {
    $registration='HKLM:\SOFTWARE\AnyLaySys\Npu'
    $old=[Environment]::GetEnvironmentVariable('GGML_BACKEND_PATH','Machine')
    $owned=(Get-ItemProperty $registration -ErrorAction SilentlyContinue).GgmlBackendPath
    if(!$old -or $old -eq $owned -or $old -eq $backend) {
        New-Item $registration -Force | Out-Null
        [Environment]::SetEnvironmentVariable('GGML_BACKEND_PATH',$backend,'Machine')
        Set-ItemProperty $registration -Name GgmlBackendPath -Value $backend
        $env:GGML_BACKEND_PATH=$backend
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NpuEnvironment {
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, UIntPtr wparam, string lparam, uint flags, uint timeout, out UIntPtr result);
}
'@
        $result=[UIntPtr]::Zero
        [void][NpuEnvironment]::SendMessageTimeout([IntPtr]0xffff,0x1a,[UIntPtr]::Zero,'Environment',2,3000,[ref]$result)
    } else { Write-Warning 'Preserved an existing third-party GGML_BACKEND_PATH. NPU selects its own installed backend.' }
}
if(Test-Path (Join-Path $Package 'qcom_npu_ep.msix')) {
    & (Join-Path $PSScriptRoot 'ep\install.ps1') -Package $Package
}
