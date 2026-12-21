$ErrorActionPreference = 'Stop'
$zones = @{
    TZCP = 'SM8750 CPU'
    TZGP = 'Adreno 830 GPU'
    TZNP = 'Hexagon V79 NPU'
    TZDD = 'SM8750 DDR'
    TZSK = 'PM8550 Skin'
    TZUS = 'PMIH010X USB'
}
Get-PnpDevice -PresentOnly -InstanceId 'ACPI\HMRH8750\*' | Out-Null
$cm = Add-Type -Name ThermalZones -Namespace Hummer -PassThru -MemberDefinition @'
[DllImport("cfgmgr32.dll", CharSet=CharSet.Unicode)]
public static extern uint CM_Locate_DevNode(out uint node, string id, uint flags);
[DllImport("cfgmgr32.dll", CharSet=CharSet.Unicode)]
public static extern uint CM_Set_DevNode_Registry_Property(uint node, uint property, string value, uint bytes, uint flags);
'@
foreach ($zone in $zones.Keys) {
    $id = "ACPI\THERMALZONE\$zone"
    $name = "Qualcomm $($zones[$zone]) Thermal Zone"
    [uint32]$node = 0
    if ($cm::CM_Locate_DevNode([ref]$node, $id, 0) -or
        $cm::CM_Set_DevNode_Registry_Property($node, 13, $name, 2 * ($name.Length + 1), 0)) { throw $id }
}
