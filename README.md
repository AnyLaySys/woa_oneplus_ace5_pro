# Windows for OnePlus Ace 5 Pro

一加 Ace 5 Pro（PKR110）的 Windows 11 ARM64 驱动、固件和应用，配合 `uefi_oneplus_ace5_pro` 使用。

## 支持清单

🟢原生屏幕🟢息屏显示🟢屏幕投放\
🟢多指触控🟢物理按键🟢振动反馈\
🟢摄像功能🟢音频输入🟢音频输出\
🟡面部识别🟢指纹识别🟢霍尔感应\
🟢闪光控制🟢红外遥控🟢近场通信\
🟢无线网络🟢蓝牙连接🟢蜂窝通信\
🟢卫星定位🟢磁北航向🟢OTG连接\
🟢USB管理🟢安卓调试🟢硬件仿真\
🟢CPU调频🟢GPU驱动🟢NPU推理\
🟢电量显示🟢融合闪充🟢旁路供电\
🟢三轴加速🟢三轴陀螺🟢三轴磁场\
🟢重力向量🟢线性加速🟢屏幕朝向\
🟢绝对姿态🟢相对姿态🟢地磁姿态\
🟢接近感应🟢光照感应🟢色温感应

## 安装与更新

首次安装使用易刷（Flash）和 Windows 11 ARM64 WIM。连接已 root 的 Android，授权 ADB 后选择「检查并备份」。安装会格式化 Windows 目标分区。

手动安装需启用测试签名并信任 [AnyLaySys.cer](AnyLaySys.cer)。以下命令均在管理员终端运行。

### 离线安装

将 `W:` 替换为 Windows 目标卷，填入本机原厂蓝牙地址。目标卷已有有效地址时可省略 `-BluetoothAddress`。用 `-WhatIf` 代替 `-Force` 可预览固件变更。

```powershell
dism /Image:W:\ /Add-Driver /Driver:".\out\drv" /Recurse /ForceUnsigned
.\build.cmd install-fw -WindowsDirectory "W:\Windows" -BluetoothAddress "XX:XX:XX:XX:XX:XX" -Force
```

### 在线更新

断开 USB 数据线，在手机上执行以下命令后重启。

```powershell
pnputil /add-driver .\out\drv\*.inf /subdirs /install
```

**开启 MTP 后只连接可信主机。** 即使手机未登录或已锁屏，主机也能以 SYSTEM 权限读写、移动和删除本地磁盘上的文件。

## 构建

签名证书和私钥存放在当前用户的 `My` 证书存储区。用 `WOA_SIGN_CERT` 指定证书指纹。构建 `qcom-audio` 需提供 16 字节的 `fw/charge/credential.bin`。

| 命令 | 构建内容 | 输出目录 |
| --- | --- | --- |
| `.\build.cmd all` | 全部驱动 | `out/drv/<组件>` |
| `.\build.cmd app` | 红外遥控、电池、USB 设备端和主机端、通信、息屏、仿真 | `out/app` |
| `.\build.cmd ollama` | Ollama | `out/qcom-npu/ollama/package` |
| `.\build.cmd sdcpp` | stable-diffusion.cpp | `out/qcom-npu/sdcpp/package` |

单独构建的目标名见 `.\build.cmd --help`。

## 许可

[项目许可](LICENSE)

D3D12 UMD 基于 [SharkyWoA/Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D/tree/0dcfca59448ad7857b46ae01ac5390ee9d8bb759)（AGPL-3.0-or-later），使用 [vkd3d-proton 3.2](https://github.com/HansKristian-Work/vkd3d-proton/tree/v3.2) 和 Turnip。