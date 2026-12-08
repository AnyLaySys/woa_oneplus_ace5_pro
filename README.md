# Windows for OnePlus Ace 5 Pro

一加 Ace 5 Pro（PKR110，代号 `hummer`，Qualcomm SM8750）的 Windows 11 ARM64 适配。仓库包含设备驱动、运行固件和配套应用，搭配 `uefi_oneplus_ace5_pro` 提供的 UEFI／ACPI 使用。

## 支持清单

🟢原生屏幕🟢多指触控🟢GPU驱动\
🟢屏幕投放🟢音频输出🟢音频输入\
🟢物理按键🟡指纹识别🟢振动反馈\
🟢摄像功能🟢闪光控制🟢红外遥控\
🟢无线网络🟢蜂窝通信🟢卫星定位\
🟢蓝牙连接🟢近场通信🟢OTG连接\
🟢电量显示🟢超级闪充🟢旁路供电\
🟢CPU调频🟢GPU调频🟢内存调频\
🟢NPU推理🟢三轴加速🟢三轴陀螺\
🟢三轴磁场🟢重力向量🟢线性加速\
🟢屏幕朝向🟢磁北航向🟢地磁姿态\
🟢相对姿态🟢绝对姿态🟢霍尔感应\
🟢接近感应🟢光照感应🟢色温感应

🟢 已支持　🟡 部分适配

## 安装与更新

首次安装使用配套的 Flash 安装工具。准备 ARM64 Windows WIM 和与当前 ColorOS 版本、槽位匹配的原厂 Android boot 镜像，先在 Android 阶段完成设备检查。Flash 负责部署 Windows、配置启动、注入驱动及固件，并安装本机的蓝牙地址和基带数据。安装会格式化 Windows 目标分区，请先备份其中的数据。

### 手工维护驱动

使用与设备 UEFI／ACPI 匹配的完整驱动目录。测试签名驱动要求目标 Windows 启用测试签名并信任发布包的签名证书。本仓库的证书是 [AnyLaySys.cer](AnyLaySys.cer)。

- **离线注入**。在管理员终端运行，`W:` 为已经展开 Windows 的目标卷。

  ```powershell
  dism /Image:W:\ /Add-Driver /Driver:".\out\drv" /Recurse /ForceUnsigned
  ```

- **在设备上更新**。复制完整驱动目录，在设备的管理员终端运行，安装完成后重启。

  ```powershell
  pnputil /add-driver ".\out\drv\*.inf" /subdirs /install
  ```

- **手工部署固件与 GPU 运行库**。准备好 `out/drv/qcom-gpu` 后运行，首次配置填写目标手机的原厂蓝牙地址。更新时可以沿用目标系统中已有的有效地址。

  ```powershell
  .\build.cmd install-fw -WindowsDirectory "W:\Windows" -BluetoothAddress "XX:XX:XX:XX:XX:XX" -Force
  ```

  将 `-Force` 换成 `-WhatIf` 可预览复制计划。实际执行会备份原有的 `d3d12.dll` 为 `qcom_d3d12_system.dll`，再安装配套入口。

传感器、相机和 NPU 的驱动目录各含两份 INF，更新时一起安装。传感器依赖音频驱动及随包安装的 `QcomSensors` 服务。若从不枚举 GNSS 的旧基带版本升级，先更新 `qcom-modem` 并重启，再安装 `qcom-gnss`。

## 功能说明

- **图形**。Adreno 830 使用 WDDM 驱动。Direct3D 10/11 使用项目的用户态驱动，Vulkan 使用 Mesa Turnip，OpenGL 使用 Zink，Direct3D 12 使用 VKD3D-Proton。
- **充电与 OTG**。音频驱动同时管理充电和 USB 角色切换。超级闪充适配 100 W SUPERVOOC，OTG 支持 USB 2.0 Host。
- **蜂窝与定位**。蜂窝功能需要使用本机的基带数据。基带停止后，需要重启设备才能恢复 IPA 数据通道。GNSS 提供 Windows 定位接口和 NMEA 串口。使用前在 Windows 设置中开启定位和应用权限，串口号在设备管理器中查看，参数为 `115200 8N1`。
- **NPU**。使用配套 UEFI 和 CDSP 固件。手工准备启动镜像时，使用 `linux_oneplus_ace5_pro` 的 `build.py -nr` 生成 `boot.img`。ARM64 ONNX Runtime 应用可注册 `qcom_npu_ep.dll` 并选择 `QcomHtpExecutionProvider`，支持的算子和模型取决于执行提供程序。Ollama 和 stable-diffusion.cpp 提供独立构建目标。

## 从源码构建

在 Windows 上准备 Visual Studio 18 Insiders、ARM64 C++ 工具链和 WDK `10.0.26100.0`。GPU 构建还需要带交叉编译工具链的 WSL，默认发行版为 `Ubuntu-26.10`，可用 `WOA_WSL_DISTRO` 覆盖。

充电和电话应用使用 .NET SDK 构建，自包含发布为 Windows ARM64。

构建脚本从当前用户的 `My` 证书存储区读取签名证书及私钥，可用 `WOA_SIGN_CERT` 指定证书指纹。音频和充电驱动构建需要 16 字节的 `fw/charge/credential.bin`。 基带服务构建使用 `fw/modem/firmware.bin` 和 `fw/modem/rfs.bin`。

在仓库根目录运行。

```powershell
.\build.cmd all
.\build.cmd app
.\build.cmd qcom-gpu
.\build.cmd --help
```

`all` 构建全部驱动，`app` 构建红外遥控、充电与电话应用。单组件可直接指定目标名，`qcom-charge` 是 `qcom-audio` 的别名。驱动包输出到 `out/drv/<组件>`。

| 应用 | 构建目标 | 输出目录 |
| --- | --- | --- |
| 红外遥控 | `ir-remote` | `out/app/ir-remote` |
| 充电与电量 | `charging-app` | `out/app/charging` |
| 电话与短信 | `modem-app` | `out/app/modem` |
| Ollama | `ollama` | `out/qcom-npu/ollama/package` |
| stable-diffusion.cpp | `sdcpp` | `out/qcom-npu/sdcpp/package` |

## 许可

项目许可见 [LICENSE](LICENSE)。第三方组件的许可和来源记录随各组件保留，固件校验值见 [fw/manifest.sha256](fw/manifest.sha256)。
