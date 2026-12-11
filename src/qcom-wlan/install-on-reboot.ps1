#Requires -RunAsAdministrator
[CmdletBinding(SupportsShouldProcess)]
param([string]$PackageDirectory)

$ErrorActionPreference = 'Stop'
if (!$PackageDirectory) { $PackageDirectory = $PSScriptRoot }
$package = Get-Item -LiteralPath $PackageDirectory
if (!$package.PSIsContainer) { throw "Expected a package directory: $PackageDirectory" }

# INSTALL_AS_SET consumes the entire directory, so it must contain only the WLAN INF.
$infs = @(Get-ChildItem -LiteralPath $package.FullName -Filter '*.inf' -File -Force -Recurse)
if ($infs.Count -ne 1 -or $infs[0].Name -ne 'qcom_wlan.inf' -or $infs[0].DirectoryName -ne $package.FullName) {
    throw 'Place qcom_wlan.inf at the root of a dedicated WLAN package directory.'
}
if (!('WoA.WlanInstaller' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace WoA {
    public static class WlanInstaller {
        public const uint InstallAsSet = 0x40;
        [DllImport("newdev.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
        public static extern bool DiInstallDriverW(IntPtr parent, string directory, uint flags, out bool needReboot);
    }
}
'@
}

if ($PSCmdlet.ShouldProcess($package.FullName, 'Stage WLAN driver for shutdown and restart Windows')) {
    $needsReboot = $false
    if (![WoA.WlanInstaller]::DiInstallDriverW([IntPtr]::Zero, $package.FullName, [WoA.WlanInstaller]::InstallAsSet, [ref]$needsReboot)) {
        throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error())
    }
    & "$env:SystemRoot\System32\shutdown.exe" /r /t 0 /c 'Apply staged WCN7861 WLAN driver'
    if ($LASTEXITCODE -ne 0) { throw "Windows restart request failed with exit code $LASTEXITCODE." }
}
