param(
    [Parameter(Mandatory=$true)][string]$PackageRoot,
    [string]$FirmwareDirectory = 'D:\image',
    [ValidateSet('a','b')][string]$BootSlot = 'a'
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$machine = Get-CimInstance Win32_ComputerSystem
if ($machine.Manufacturer -ne 'OnePlus' -or $machine.Model -ne 'Ace 5 Pro' -or $env:PROCESSOR_ARCHITECTURE -ne 'ARM64') { throw 'OnePlus Ace 5 Pro ARM64 required' }
$root = 'C:\ProgramData\Qcom\Modem'
foreach ($dir in @('ro\firmware','ro\pd','ro\rfs\firmware\image','ro\efs','ro\pfm\licenses','rw\efs')) {
    New-Item -ItemType Directory -Path "$root\$dir" -Force | Out-Null
}
if (!(Test-Path "$FirmwareDirectory\modem.mdt") -or !(Test-Path "$FirmwareDirectory\ipa_fws.mdt")) { throw 'MPSS and IPA firmware missing' }
Get-ChildItem $FirmwareDirectory -File | Where-Object Name -Match '^(modem|modem_dtb|ipa_fws)\.(mdt|b[0-9]{2})$' | Copy-Item -Destination "$root\ro\firmware" -Force
Get-ChildItem $FirmwareDirectory -Filter '*.jsn' -File -Recurse | Copy-Item -Destination "$root\ro\pd" -Force
foreach ($name in @('modem_pr','modem_oem')) {
    Copy-Item "$FirmwareDirectory\$name" "$root\ro\rfs\firmware\image" -Recurse -Force
}
Copy-Item "$PackageRoot\ro\pfm\licenses\*.pfm" "$root\ro\pfm\licenses" -Force
$parts = @{ modemst1='modemst1'; modemst2='modemst2'; fsg='fsg'; fsc='fsc'; oplusdycnvbk='oplusdycnvbk'; "oplusstanvbk_$BootSlot"='oplusstanvbk' }
$raw = [IO.FileStream]::new('\\.\PhysicalDrive5',[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
try {
    $head = [byte[]]::new(32768)
    if ($raw.Read($head,0,$head.Length) -ne $head.Length -or [Text.Encoding]::ASCII.GetString($head,4096,8) -ne 'EFI PART') { throw 'Invalid UFS GPT' }
    $lba = [BitConverter]::ToUInt64($head,4168)
    $count = [BitConverter]::ToUInt32($head,4176)
    $stride = [BitConverter]::ToUInt32($head,4180)
    if ($count -gt 256 -or $stride -ne 128) { throw 'Unsupported GPT' }
    $table = [byte[]]::new([int]([Math]::Ceiling(($count*$stride)/4096.0)*4096))
    $null = $raw.Seek([int64]($lba*4096),[IO.SeekOrigin]::Begin)
    if ($raw.Read($table,0,$table.Length) -ne $table.Length) { throw 'Short GPT read' }
    $found = @()
    for ($i=0; $i -lt $count; $i++) {
        $offset = $i*$stride
        $name = [Text.Encoding]::Unicode.GetString($table,$offset+56,72).Trim([char]0)
        if (!$parts.ContainsKey($name)) { continue }
        $first = [BitConverter]::ToUInt64($table,$offset+32)
        $last = [BitConverter]::ToUInt64($table,$offset+40)
        $size = [int64](($last-$first+1)*4096)
        if (!$first -or $size -le 0 -or $size -gt 20971520) { throw "Invalid EFS partition: $name" }
        $data = [byte[]]::new($size)
        $null = $raw.Seek([int64]($first*4096),[IO.SeekOrigin]::Begin)
        if ($raw.Read($data,0,$data.Length) -ne $data.Length) { throw "Short EFS read: $name" }
        $target = "$root\ro\efs\$($parts[$name])"
        if (!(Test-Path $target)) { [IO.File]::WriteAllBytes($target,$data) }
        $found += $name
    }
    if ($found.Count -ne $parts.Count) { throw 'EFS partitions missing' }
} finally { $raw.Dispose() }
foreach ($component in @('qcom-smmu','qcom-modem','qcom-wwan')) {
    $inf = Join-Path $PackageRoot "$component\$($component.Replace('-','_')).inf"
    & pnputil.exe /add-driver $inf /install
    if ($LASTEXITCODE -notin @(0,259,3010)) { throw "Driver install failed: $component ($LASTEXITCODE)" }
}
& pnputil.exe /scan-devices
Get-PnpDevice -PresentOnly | Where-Object InstanceId -Match 'HMRM8750|HMRW8750' | Format-Table Status,FriendlyName,InstanceId -AutoSize
