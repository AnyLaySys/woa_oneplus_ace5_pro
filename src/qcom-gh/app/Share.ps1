param([string]$Adapter)
$ErrorActionPreference = 'Stop'
$tap = @(Get-CimInstance Win32_NetworkAdapter -Filter "ServiceName='tap0901'" | Where-Object { !$Adapter -or $_.NetConnectionID -eq $Adapter })
if ($tap.Count -ne 1) { throw 'Expected one TAP adapter' }
$manager = New-Object -ComObject HNetCfg.HNetShare
$connections = @{}
foreach ($connection in $manager.EnumEveryConnection) {
    $id = $manager.NetConnectionProps($connection).Guid
    $connections[$id] = $manager.INetSharingConfigurationForINetConnection($connection)
}
$target = $connections[$tap[0].GUID]
if (!$target) { throw 'TAP unavailable' }
$physical = @{}
Get-NetAdapter -Physical | Where-Object Status -eq Up | ForEach-Object { $physical[$_.ifIndex] = $_.InterfaceGuid }
$route = Get-NetRoute -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue |
    Sort-Object { $_.RouteMetric + $_.InterfaceMetric } | Select-Object -First 1
if (!$route) {
    if ($Adapter) { throw 'No Internet connection' }
    return
}
$guid = $physical[$route.ifIndex]
if (!$guid -or !$connections[$guid]) { throw 'Default route cannot be shared' }
$source = $connections[$guid]
$shared = @($connections.Values | Where-Object SharingEnabled)
if ($shared.Count -and (!$target.SharingEnabled -or $target.SharingConnectionType -ne 1)) { throw 'Another connection is already shared' }
if ($source.SharingEnabled -and $source.SharingConnectionType -eq 0 -and $target.SharingEnabled) {
    Start-Service SharedAccess
    if (!$Adapter -or (Get-NetUDPEndpoint -LocalPort 67 -LocalAddress (Get-NetIPAddress -InterfaceAlias $Adapter -AddressFamily IPv4).IPAddress -ErrorAction SilentlyContinue)) { return }
}
$old = $shared | Where-Object SharingConnectionType -eq 0
try {
    if ($Adapter -and $target.SharingEnabled) { $target.DisableSharing() }
    if ($old) { $old.DisableSharing() }
    $source.EnableSharing(0)
    if (!$target.SharingEnabled) { $target.EnableSharing(1) }
    Start-Service SharedAccess
    if (!$source.SharingEnabled -or !$target.SharingEnabled) { throw 'ICS did not start' }
} catch {
    if ($source.SharingEnabled) { $source.DisableSharing() }
    if ($old) { $old.EnableSharing(0) }
    if ($shared.Count -and !$target.SharingEnabled) { $target.EnableSharing(1) }
    throw
}
