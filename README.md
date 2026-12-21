# Windows for OnePlus Ace 5 Pro

一加 Ace 5 Pro（PKR110）的 Windows 11 ARM64 驱动、固件和应用，配合 `uefi_oneplus_ace5_pro` 使用。

## 支持清单

🟢原生屏幕🟢息屏显示🟢屏幕投放\
🟢多指触控🟢物理按键🟢振动反馈\
🟢摄像功能🟢闪光控制🟢红外遥控\
🟡面部识别🟢指纹识别🟢霍尔感应\
🟢音频输入🟢音频输出🟢OTG连接\
🟢无线网络🟢蓝牙连接🟢近场通信\
🟢蜂窝通信🟢卫星定位🟢磁北航向\
🟢GPU驱动🟢NPU推理🟢硬件仿真\
🟢CPU调频🟢GPU调频🟢内存调频\
🟢电量显示🟢融合闪充🟢旁路供电\
🟢三轴加速🟢三轴陀螺🟢三轴磁场\
🟢重力向量🟢线性加速🟢屏幕朝向\
🟢绝对姿态🟢相对姿态🟢地磁姿态\
🟢接近感应🟢光照感应🟢色温感应

## 安装与更新

首次安装用 Flash。准备 ARM64 Windows WIM，先在 Android 中检查设备并提取本机基带数据。安装会格式化目标分区。

手工安装需匹配 UEFI／ACPI、启用测试签名并信任 [AnyLaySys.cer](AnyLaySys.cer)。传感器、相机和 NPU 的两份 INF 均需安装。

在管理员终端离线注入，`W:` 为已展开 Windows 的卷。

```powershell
dism /Image:W:\ /Add-Driver /Driver:".\out\drv" /Recurse /ForceUnsigned
```

在手机上用管理员终端更新。先断开 USB 连接，运行 USB 安装脚本，再更新其余驱动。脚本将旧版 AceMtp 登录任务和 Mtp.exe 替换为自动启动的 ARM64 内核驱动 qcom_mtp.sys。返回 3010 时先重启。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\out\drv\qcom-ucm\install-mtp.ps1
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Get-ChildItem .\out\drv -Directory -Exclude qcom-ucm,qcom-urs | ForEach-Object {
    pnputil /add-driver "$($_.FullName)\*.inf" /subdirs /install
}
```

**USB 文件访问权限**　内核 MTP 以 SYSTEM 身份访问带盘符的本地磁盘。无需登录或解锁，接入的 USB 主机可读取、写入、改名、移动和删除 SYSTEM 有权操作的文件。只连接可信主机。驱动跳过重解析点，卷的只读状态、文件 ACL 和共享锁仍然生效。

使用 `build.cmd qcom-ucm` 构建并签名。已有 USB 驱动和接口配置时，断开数据线后给上述安装脚本添加 `-MtpOnly` 即可仅更新 MTP。离线注入 INF 不会单独注册此驱动，首次启动后仍需执行安装脚本。使用 `sc.exe query qcom_mtp` 检查状态。如需停用，断开数据线后执行 `sc.exe config qcom_mtp start= disabled` 和 `sc.exe stop qcom_mtp`。控制器未完成底层 I/O 时，停止驱动仍可能等待。

首次启动后，在手机的管理员 PowerShell 中运行 `.\src\qcom-thermal\Set-ThermalZoneNames.ps1`，按设备实例为六个 ACPI 温区设置名称。

离线安装固件前填入本机原厂蓝牙地址。已有有效地址可省略 `-BluetoothAddress`，将 `-Force` 换成 `-WhatIf` 可预览。

```powershell
.\build.cmd install-fw -WindowsDirectory "W:\Windows" -BluetoothAddress "XX:XX:XX:XX:XX:XX" -Force
```

## 构建

驱动需要 Visual Studio 18 Insiders、ARM64 C++ 工具链和 WDK `10.0.26100.0`。GPU 和 NPU 需要 WSL，GPU 默认使用 `Ubuntu-26.10`，可用 `WOA_WSL_DISTRO` 覆盖。电池、通信、息屏和仿真应用面向 .NET 8。

签名证书及私钥放在当前用户的 `My` 证书存储区，可用 `WOA_SIGN_CERT` 指定指纹。`qcom-audio` 需要 16 字节的 `fw/charge/credential.bin`，`qcom-modem` 需要 `fw/modem/firmware.bin` 和 `fw/modem/rfs.bin`。

`.\build.cmd all` 构建驱动至 `out/drv/<组件>`，`.\build.cmd app` 构建下表前五项。单独构建时指定目标，完整用法见 `.\build.cmd --help`。

| 应用 | 构建目标 | 输出目录 |
| --- | --- | --- |
| 红外遥控 | `ir-remote` | `out/app/ir-remote` |
| 电池 | `battery-app` | `out/app/battery` |
| 通信 | `telephony-app` | `out/app/telephony` |
| 息屏 | `scr-off-app` | `out/app/scr-off` |
| [仿真](src/qcom-gh/app/wsl/README.md) | `emulation-app` | `out/app/emulation` |
| Ollama | `ollama` | `out/qcom-npu/ollama/package` |
| stable-diffusion.cpp | `sdcpp` | `out/qcom-npu/sdcpp/package` |

[项目许可](LICENSE)

D3D12 UMD 基于 [SharkyWoA/Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D/tree/0dcfca59448ad7857b46ae01ac5390ee9d8bb759)（AGPL-3.0-or-later），于 2026-12-20 适配 Adreno 830，配合 [Droid-VM/vkd3d-proton](https://github.com/Droid-VM/vkd3d-proton) 和 Turnip 使用。旧版系统若已替换 `System32\D3D12.dll`，升级时需恢复匹配系统版本的微软原版文件。