# On this PKR110 only. Verify package mapping before changing any device.
[CmdletBinding(SupportsShouldProcess)]
param()
$ErrorActionPreference='Stop'
$drivers=Get-WindowsDriver -Online
$items=@(
    @('oem109.inf','oem105.inf','jiiov_fp.inf','26.12.18.32','26.12.18.30'),
    @('oem106.inf','oem105.inf','jiiov_fp.inf','26.12.18.31','26.12.18.30'),
    @('oem110.inf','oem47.inf','syna_touch.inf','26.12.14.4','26.12.14.2'),
    @('oem111.inf','oem58.inf','qcom_gpu.inf','26.12.17.3','26.12.17.1'),
    @('oem108.inf','oem47.inf','syna_touch.inf','26.12.14.3','26.12.14.2'),
    @('oem107.inf','oem58.inf','qcom_gpu.inf','26.12.17.2','26.12.17.1')
)
foreach($item in $items){
    foreach($index in 0,1){
        $driver=$drivers | Where-Object Driver -eq $item[$index]
        if(!$driver -or (Split-Path $driver.OriginalFileName -Leaf) -ne $item[2] -or
           $driver.Version.ToString() -ne $item[3+$index]){throw "Package mismatch $($item[$index])"}
    }
}
foreach($item in $items){
    if($PSCmdlet.ShouldProcess($item[0],"Remove trial driver and restore $($item[1])")){
        pnputil.exe /delete-driver $item[0] /uninstall
        if($LASTEXITCODE -notin 0,3010){throw "Driver removal failed $LASTEXITCODE"}
    }
}
