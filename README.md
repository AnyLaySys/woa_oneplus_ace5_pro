# Windows for OnePlus Ace 5 Pro

`woa_oneplus_ace5_pro` 是 OnePlus Ace 5 Pro / PKR110（设备代号 `hummer`，Qualcomm SM8750）的 Windows on ARM 适配工程，包含设备驱动、运行固件及统一构建、部署入口。

Windows 驱动配合 `uefi_oneplus_ace5_pro` 的 UEFI/ACPI 使用；Linux 适配由 `linux_oneplus_ace5_pro` 维护。

## 适配状态

| 🟢原生屏幕 | 🟢多指触控 | 🟡指纹识别 |
| --- | --- | --- |
| 🟢物理按键 | 🟢GPU驱动 | 🟢无线网络 |
| 🟢蓝牙连接 | 🟢近场通信 | 🟢OTG连接 |
| 🟢音频输出 | 🟢音频输入 | 🟢振动反馈 |
| 🟢电量显示 | 🟢快速充电 | 🟢CPU调频 |
| 🟢GPU调频 | 🟢红外遥控 | 🟢三轴加速 |
| 🟢三轴陀螺 | 🟢三轴磁场 | 🟢重力向量 |
| 🟢线性加速 | 🟢屏幕朝向 | 🟢磁北航向 |
| 🟢相对姿态 | 🟢绝对姿态 | 🟢地磁姿态 |
| 🟢霍尔感应 | 🟢接近感应 | 🟢光照感应 |
| 🟢色温感应 | | |

## 驱动组件

| 组件 | 硬件与功能 |
| --- | --- |
| `qcom-smmu` | Apps SMMU 流表、翻译上下文及 TLB 同步 |
| `syna-touch` | Synaptics S3910 多点触控 |
| `qcom-audio` | Qualcomm ADSP 音频、SIA9177 功放、WCD9395 编解码器、普通充电、UFCS、100 W 型号的 SUPERVOOC、USB 2.0 Host/OTG |
| `qcom-wlan` | Qualcomm WCN7861 Wi-Fi |
| `qcom-bt` | Qualcomm WCN7861 蓝牙、配对、键鼠、A2DP、LE 与 GATT |
| `ti-batt` | Texas Instruments BQ28Z610 双电芯电量计、电池电量显示 |
| `qcom-cpupwr` | SM8750 CPU 调频、温控及休眠 |
| `qcom-keys` | 物理按键、PMIH010x 振动、AKM AK09970 三段拨键 |
| `qcom-sensors` | 环境光、色温、自动旋转、加速度、陀螺仪、磁场、姿态、计步、活动状态、接近检测及霍尔传感器 |
| `nxp-nfc` | NXP SN220T NFC 读卡接口 |
| `jiiov-fp` | Jiiov JV0301 WBDI 指纹设备接口 |
| `qcom-ir` | 红外发射及 Samsung M5 电源遥控 App |
| `qcom-cam` | Sony IMX906 主摄控制与 AVStream 视频接口 |
| `qcom-modem` | MPSS、QTEE、QRTR、RMTFS、运营商配置、双卡与短信控制 |
| `qcom-gnss` | 高通卫星定位、Windows 原生定位接口与 NMEA 串口 |
| `qcom-wwan` | MBBCx / NetAdapterCx 原生蜂窝网络与 IPA / QMAP 数据通道 |
| `qcom-npu` | Qualcomm Hexagon NPU 的 CDSP、FastRPC、Windows MCDM 调度、ONNX Runtime 执行提供程序与 GGML 聊天后端 |
| `qcom-gpu` / `mesa` | Adreno 830 硬件桌面、D3D10/11、D3D12、OpenGL 与 Vulkan，GPU 调频及温控 |

触控按下、长按及物理按键提供振动反馈，音量到达上下限时提供双振反馈。三段拨键上档静音并关闭振动，中档恢复声音并关闭振动，下档恢复声音和振动。

## 目录

| 路径 | 内容 |
| --- | --- |
| `src/<组件>` | 设备驱动源码 |
| `src/mesa` | GPU 用户态后端、Mesa 补丁及运行库源码 |
| `src/qcom-ir/app` | 红外遥控 App |
| `src/qcom-modem/app` | 通信应用 |
| `src/qcom-npu/ollama` | Ollama 官方前端与 NPU 后端适配 |
| `fw` | 运行固件、配置及来源记录 |
| `AnyLaySys.cer` | 公开测试签名证书 |
| `build.cmd` | 构建、签名及固件部署入口 |
| `out/drv` | 签名驱动包及运行载荷 |
| `out/app` | 应用程序产物 |

编译中间文件位于 `out/<组件>/ARM64/Release`，GPU 源码和编译缓存位于 `out/mesa`。`out` 已由 `.gitignore` 排除，可重新生成。

## 构建

在 Windows 上准备以下环境：

- Visual Studio 18 Insiders：`C:\Program Files\Microsoft Visual Studio\18\Insiders`。
- WDK `10.0.26100.0`：包含 ARM64 工具链、SignTool 和 Inf2Cat。
- GPU 交叉编译：已配置工具链的 WSL `Ubuntu-26.10`，可用 `WOA_WSL_DISTRO` 指定其他发行版。
- 签名证书：默认使用当前用户 My 证书存储中的 `AnyLaySys` 证书及私钥，指纹为 `FF7908A360512CF12E08C0BD99625830C1EA4E6D`，可用 `WOA_SIGN_CERT` 覆盖。
- UFCS 认证材料：构建音频前准备 `fw/charge/credential.bin`，大小为 16 字节。

在仓库根目录的管理员 PowerShell 中运行：

```powershell
.\build.cmd all
.\build.cmd qcom-audio
.\build.cmd --help
```

`all` 编译全部驱动；单组件可指定 `qcom-sensors`、`qcom-gpu` 等目标，完整列表见 `--help`，配置统一为 **Release / ARM64**。红外遥控 App 单独运行 `.\build.cmd ir-remote`。

NPU 第三方应用单独运行 `build.cmd ollama` 或 `build.cmd sdcpp`。构建逻辑统一维护在 `build.cmd`，适配代码和补丁在 `src/qcom-npu/ollama`、`src/qcom-npu/sdcpp`；完整上游源码自动下载到仓库外的 `%LOCALAPPDATA%\WoA\SourceCache\qcom-npu`，NPU 的编译工作副本、中间文件和第三方应用产物位于 `out/qcom-npu`，完整驱动包位于 `out/drv/qcom-npu`。构建时按需展开 `out/qcom-npu/build.py`，源码目录不维护分散的 Python 构建脚本。

NPU 编译目录按组件归到 `driver`、`ggml`、`ollama`、`sdcpp`；各组件的 `build` 保存编译中间文件，第三方应用的 `package` 保存可部署文件。共用的 DSP GGML 运行库放在 `ggml/runtime`。

驱动包输出到 `out/drv/<组件>`，安装时复制完整目录。特殊产物如下：

GPU INF 同时注册 Iris H.264 硬件编码器，并在用户登录时自动设置 H.264 硬件优先项。重装 Windows 或新建用户后，安装完整 GPU 驱动包并重新登录即可生效，无需单独配置截图工具；超出硬件能力时允许软件回退。

| 目标 | 包内容或输出 |
| --- | --- |
| `qcom-audio` | 音频、充电及 USB 管理驱动，附带 `ADSP` 固件和 `credential.bin` |
| `qcom-sensors` | HID 驱动、原生 SensorsCx 驱动及 `QcomSensors` 服务，两份 INF 均需安装 |
| `qcom-cam` | 主摄控制器、AVStream 视频驱动，两份 INF 均需安装 |
| `qcom-npu` | `out/drv/qcom-npu`：FastRPC、MCDM、ONNX Runtime 执行提供程序及 `CDSP` 固件，两份 INF 均需安装 |
| `qcom-gpu` | WDDM 驱动、ARM64/x64 用户态后端、D3D12 运行库及固件，全部位于 `out/drv/qcom-gpu` |
| `ir-remote` | `out/app/ir-remote` |
| `modem-app` | `out/app/modem` |
| `qcom-gnss` | `out/drv/qcom-gnss` |
| `ollama` | `out/qcom-npu/ollama/package` |
| `sdcpp` | `out/qcom-npu/sdcpp/package` |

充电和 USB 角色管理集成在音频驱动中，`qcom-charge` 构建目标为 `qcom-audio` 的别名。修改 ADSP 通道后，依次构建 `qcom-audio` 和 `qcom-sensors`。

## 固件部署与安装

目标设备使用配套 UEFI/ACPI，ARM64 Windows 启用测试签名并信任 `AnyLaySys.cer`。UEFI 启动前需能读取目标 Windows 卷。

1. 在首次启动前，将完整驱动目录安装到离线 Windows 镜像，使驱动及随包固件进入 DriverStore。以下 `W:` 替换为目标 Windows 卷：

   ```powershell
   dism /Image:W:\ /Add-Driver /Driver:".\out\drv" /Recurse /ForceUnsigned
   ```

2. 构建 `qcom-gpu` 后复制固件和 D3D12 运行库，首次配置时填写本机原厂蓝牙地址：

   ```powershell
   .\build.cmd install-fw -WindowsDirectory "W:\Windows" -BluetoothAddress "XX:XX:XX:XX:XX:XX" -Force
   ```

   `-WhatIf` 预览复制计划，`-Force` 允许替换 Windows 原有的 D3D12 入口和已有文件。原始 `d3d12.dll` 备份为 `System32/qcom_d3d12_system.dll`，后续更新保留该备份。后续更新可省略蓝牙地址，沿用目标上已有的有效 `address.bin`。

3. 将完整 `out/drv` 目录复制到设备，在目标手机的管理员 PowerShell 中安装：

   ```powershell
   pnputil /add-driver ".\out\drv\*.inf" /subdirs /install
   ```

   CPU 调频在驱动入口注册 PEP，Flash 在离线阶段将其登记为引导加载的内核服务，无需手动创建根设备。传感器由配套 UEFI 自动枚举为 `ACPI\HMRS0001`、`ACPI\HMRS0002` 和 `ACPI\HMRS0003`，无需创建根设备。传感器运行依赖音频驱动及随包安装的 `QcomSensors` 服务。

4. NPU 使用配套 UEFI 和 `linux_oneplus_ace5_pro/build.py -nr` 生成的 `boot.img`。DISM 或 PnPUtil 安装两份 NPU INF 后，`qcom_npu` 自动枚举 `QCOM\NPU8750` 计算子设备，子设备报告 ACPI 总线并转发父设备的标准 ACPI 接口，Windows 自动绑定和启动 MCDM，无需创建 ROOT 设备或执行开机脚本。Flash 在 DISM 安装后登记离线 NPU 服务路径，供 UEFI 首次启动时定位 CDSP 固件。在线更新可选用 `src/qcom-npu/deploy.ps1`：

   ```powershell
   .\src\qcom-npu\deploy.ps1 -Package .\out\drv\qcom-npu
   ```

   `build.cmd qcom-npu` 编译 FastRPC 驱动、MCDM 计算驱动、原生 ONNX Runtime 执行提供程序和固定 b12359 版本的 GGML Hexagon 后端，并自动获取和校验 V79 DSP 运行库。`deploy.ps1` 可用于在线更新和安装可选 Windows ML 扩展；计算设备由底层驱动枚举。固件、运行库、`qcom_npu_ep.dll` 和 `GGML/qcom_npu_ggml.dll` 全部由 DriverStore 管理。

   ARM64 ONNX Runtime 1.24+ 程序可通过 `RegisterExecutionProviderLibrary` 注册 `qcom_npu_ep.dll`，选择 `QcomHtpExecutionProvider`。`src/qcom-npu/ep/client.h` 提供自动定位 DriverStore、注册和选择设备的辅助函数：

   ```cpp
   Ort::Env environment(ORT_LOGGING_LEVEL_WARNING, "my-app");
   const OrtEpDevice* device = qcom_npu::Register(environment);
   Ort::SessionOptions options;
   qcom_npu::Attach(environment, options, device);
   Ort::Session session(environment, L"model.onnx", options);
   ```

   原始 ONNX 支持静态 FP32、最多四维的 Add/Sub/Mul/Div、Relu/Sigmoid/Tanh/Exp/Sqrt/Abs/Neg、Softmax、二维 MatMul、部分 Conv/MaxPool 和常量形状 Reshape。支持的节点由 Hexagon 执行，其他节点可由 ONNX Runtime 的 CPU 提供程序执行；`Attach` 的第四个参数设为 `true` 可禁止 CPU 回退。也保留一个静态 FP16 输入和输出的预编译 HTP `EPContext` 接口。

   驱动构建同时生成签名的 `qcom_npu_ep.msix`。部署脚本在当前交互用户下注册 Windows ML 执行提供程序扩展，支持使用新 Windows ML 提供程序目录的应用发现设备。DirectML 的 Direct3D 12 用户态驱动接口尚未实现；自带旧版、不同架构或私有运行时的软件仍需适配。

   `build.cmd ollama` 构建并签名 Ollama 0.40.18 的 Windows ARM64 本地适配版，完整产物位于 `out/qcom-npu/ollama/package`，适配源位于 `src/qcom-npu/ollama`。构建自动获取并校验 Go 与交叉编译器，设备无需 SDK。该包包含相同版本官方源码编译的 ARM64 图形前端，保留官方界面、模型管理、命令行和 HTTP 接口。

   复制完整产物到设备，运行 `install.ps1` 安装到 `%LOCALAPPDATA%/Programs/Ollama`，加入用户 PATH 并由官方前端管理后台服务与登录启动。桌面“Ollama”打开图形对话界面。使用正常的 `ollama pull`、`ollama run` 下载和运行模型，无需在下载时指定 NPU；`ollama ps` 显示模型的 CPU/NPU 分配，`ollama stop` 释放模型。第三方客户端可使用 `http://127.0.0.1:11434` 或 OpenAI 兼容地址 `http://127.0.0.1:11434/v1`。

   Ollama 从已安装驱动自动定位 Hexagon 后端并刷新旧的自有路径。默认要求模型前向计算的全部算子由 V79 HTP/HMX/HVX 执行；不支持的算子会报错，禁止静默回退到 CPU。输入嵌入也放在 NPU，分词、采样和程序控制仍使用 CPU。默认使用 sustained_high_performance 功耗模式、上下文 2048、批次 128、两个驻留模型和每模型一个推理请求，保留显式设置。模型大小、量化格式和上下文缓存仍影响能否完整加载；默认严格检查由 `GGML_NPU_REQUIRE_FULL_OFFLOAD=1` 控制。官方安装包更新会替换本地适配后端，升级后需重新构建并安装本仓库版本。

   驱动为新进程注册机器级 `GGML_BACKEND_PATH`，指向 DriverStore 的 Hexagon 后端，保留用户已有的第三方路径。兼容动态后端 ABI 3 的 ARM64 GGML 程序可通过标准 `ggml_backend_load_all()` 枚举 `HTP0: Qualcomm Hexagon V79 NPU`；封装的私有后端、x64 程序或不同 ABI 仍需适配。

   MCDM 将实际推理提交给 Windows 调度，依据 DSP 完成通知累计执行时间。模型、KV 缓存和计算缓冲区登记为已有系统内存，完成驻留后再提交，避免另外分配后备副本，供 Windows 按进程和适配器统计真实共享占用。任务管理器的约 0.9 MiB 专用段是驱动预留的调度内存，模型使用共享系统内存。配套 UEFI 暴露完整 SMMU 资源后，模型缓冲区使用物理地址 4 GiB 以上的非连续内存，预算取该范围 Windows 可见内存并预留 1 GiB；低地址内存留给固件通信。V79 的 32 位虚拟地址通过约 1.75 GiB 的映射窗口复用，可处理总占用超过 4 GiB 的模型；单个张量连同保护页仍须不超过 512 MiB。驱动最多接入八个独立推理进程，共用全局内存预算。MCDM 为各进程管理独立虚拟地址空间并按时间片共享执行引擎，RPC 回复、缓冲区和 DSP 保护域按进程隔离；未执行的任务在抢占后重新提交，退出一个进程会释放其资源。驱动在执行前恢复所需映射，并回收空闲缓冲区的映射以复用窗口。多个模型能否同时驻留仍取决于可用内存。同步 RPC 使用高精度休眠等待，页表采用批量写入；静态缓冲区默认按 256 MiB 分组以减少映射往返。设置用户环境变量 `GGML_HEXAGON_POWER_MODE=balanced` 可切换平衡模式，重启 Ollama 后生效。

5. 重启设备。

固件由驱动包安装或由 `install-fw` 复制，位置如下：

| 输入 | 安装位置 |
| --- | --- |
| `fw/adsp`、`fw/charge/credential.bin` | 音频包的 DriverStore 目录，ADSP 由 UEFI 预加载 |
| `fw/sia9177/voice.bin`、`speaker.bin` | 音频包的 DriverStore 目录，由通话状态和听筒／免提切换自动加载 |
| `fw/sensors.bin` | 传感器服务内嵌的传感器配置和配套语音算法，启动时自动提供给 ADSP |
| `fw/modem/*.bin` | 基带服务内嵌的通用固件和运营商配置，启动时自动提供到 `ProgramData/Qcom/Modem/ro`；逐机 NV、射频校准和 PFM 授权由 Flash 在 Android 提取并安装 |
| `fw/cdsp` | NPU 包的 DriverStore 目录，由 UEFI 认证加载 |
| `fw/gpu/gen80000_zap.mbn`、`fw/gpu/vpu35_4v.mbn` | GPU 包的 DriverStore 目录 |
| `fw/gpu` 的 GMU/SQE/AQE 固件 | Windows 目录下 `System32/drivers/qcom-gpu` |
| `out/drv/qcom-gpu` 的 D3D12/DXGI 运行库 | Windows 目录下 `System32`，由 `build.cmd install-fw` 复制 |
| `fw/sia9177`、`fw/wcd9395` | Windows 目录下 `System32/drivers` 的同名目录 |
| `fw/wcn7861`、`fw/wcn7861-bt` | Windows 目录下 `System32/drivers` 的同名目录，蓝牙地址存为 `address.bin` |

OpenGL 使用 Zink 与 Turnip，复用 Vulkan 的 GPU 呈现路径。ARM64/x64 OpenGL 后端随 GPU 驱动安装到 DriverStore，无需向应用目录复制 DLL。

Turnip 的 Windows Vulkan swapchain 直接导入 DXGI 后缓冲区的线性共享内存，应用渲染后直接呈现，不再复制整帧。swapchain 固定为三张图像，仅获取当前原生后缓冲区；再次获取已持有的当前图像时遵守超时，呈现或释放后唤醒等待者。获取信号量和 fence 覆盖原生上下文的可用性等待及一个无像素操作的 GPU 完成标记。命令参数复制、应用主动请求的资源传输和 Windows 桌面合成仍按各自语义执行。

Windows 交付构建排除内部日志输出、GPU 跟踪、命令流导出、RMV、Gallium 调试包装器、HUD 和着色器文件导出；应用错误回调与主动请求的着色器内存表示保留。构建不生成 PDB/MAP，固件使用的固定地址内存区及必要同步保留。

D3D12 使用 VKD3D-Proton 与 Turnip，构建时直接合并到 `out/drv/qcom-gpu`。重装 Windows 后，通过 DISM 或 PnPUtil 安装 GPU 驱动，再运行 `build.cmd install-fw` 将配套运行库复制到目标 Windows；无需单独的安装脚本。该命令备份并替换 Windows 的 D3D12 入口，保留原文件权限。

## 许可

触控目录保留上游 GPLv3 许可证，网络部分文件采用 BSD-3-Clause-Clear。各组件的许可证及固件来源记录保留在对应目录中。

## 统一 SMMU 管理

`qcom_smmu` 由固件的 `ACPI\HMRI8750` 节点枚举，在设备管理器的系统设备下显示为 Qualcomm SM8750 SMMU。使用 `build.cmd qcom-smmu` 编译并签名，再用 `pnputil /add-driver <驱动包目录>\qcom_smmu.inf /install` 安装；重装系统时可用 DISM 离线注入该包。无需手工创建服务或 ROOT 设备。

INF 将 `qcom_smmu` 注册为 Boot Bus Extender 组的 boot-start 服务，内核接口为 `\Device\QcomSmmu`。驱动在 `DriverEntry` 中完成初始化，早于设备节点启动；所有客户端仍声明服务依赖。SMMU 承载运行中的 DMA，设备节点禁止正常停止及移除，更新驱动后需重启。

WLAN、触摸、红外、音频、传感器共享的 ADSP 通道及相机 JPEG DMA 使用启用 Stage-1 翻译的恒等映射，DMA 地址保持不变，映射范围为 `0x80000000..0xFFFFFFFF`。IPA 使用独立上下文和 4 KiB 页表，仅映射自身 DMA 缓冲区、IPA 固件、SMEM 项及原厂要求的 IMEM 基带表。NPU、Iris 视频和相机的专用页表由各自客户端维护，流表及上下文分配、回收、故障恢复和 TLB 同步统一交给 `qcom_smmu`。客户端必须先确认 DMA 已停止，才能释放翻译上下文及页表。

UFS 与开机显示保留固件路由；Adreno 自身的独立 GPU SMMU 仍由 GPU 驱动管理。相机及显示保留必要的只读寄存器校验。共享恒等映射不提供外设间的内存隔离，也不代表启用了 Windows 内核 DMA 保护。


## 基带

`build.cmd qcom-modem` 构建基带驱动和自动服务，`build.cmd qcom-wwan` 构建原生蜂窝网卡。IPA 使用共享 `qcom-smmu` 驱动；UEFI 通过 `ACPI\HMRM8750` 和 `ACPI\HMRW8750` 枚举设备，并在退出启动服务时释放高通 QTEE 资源。

安装签名驱动包中的 INF 后，Windows 自动启动 `qcom_modem_service`，依赖 `qcom_smmu` 和 `qcom_modem`，异常退出后自动重启。`build.cmd qcom-modem` 仅将 `fw/modem/firmware.bin` 和 `rfs.bin` 的通用数据嵌入服务，自动补齐或修复 `C:\ProgramData\Qcom\Modem\ro` 中的 MPSS、IPA、PD-Mapper 和运营商配置，相同内容不重复写入。逐机 EFS/NV、射频校准和 PFM 授权由 Flash 在 Android 模式通过 ADB/root 只读提取并校验后安装到 `ro/efs` 和 `ro/pfm/licenses`；缺少本机数据时服务返回错误，不使用其他设备副本。EFS 更新保存在 `rw`，只为缺少的文件复制初始种子，已有运行数据保持不变，不写 Android EFS 或 RPMB。

保留固件和 Windows 物理内存检查、共享 RPMh 投票及 DMA 生命周期校验。初始化失败向 Windows 返回错误，触发服务自动恢复；无需采集器、手动初始化脚本或额外启动任务。
IPA 的私有映射包括 SM8750 原厂 `sun-ipa.dtsi` 指定的 `0x14683000..0x14684FFF` IMEM 表。硬件请求队列随设备电源状态暂停，IPA 初始化串行执行；停止、重置或释放 DMA/SMMU 失败时保留所有映射和缓冲区，须重启恢复，避免硬件写入已重新分配的系统内存。当前停止后的 IPA 初始化需要重启，尚不支持完整的基带休眠恢复。


`src/qcom-modem/app` 是配套的 WinUI 通信应用，运行 `build.cmd modem-app` 构建 ARM64 自包含产物到 `out/app/modem`，以登录用户运行产物中的 `Telephony.exe`。应用连接 `Telephony` 管道，提供双卡状态、拨号、短信、联系人与通话记录，支持竖屏布局及托盘常驻。基带服务根据通话状态自动启停音频，支持听筒、免提、静音及双卡 VSID。厂商语音图和配套算法已通过设备通话试听验证，固件来源与校验值见 `fw/sia9177` 和 `fw/manifest.sha256`。

## 卫星定位

`build.cmd qcom-gnss` 构建 UMDF 定位驱动，依赖基带驱动枚举的 `QCOM\GNSS8750` 子设备及已运行的 `qcom_modem_service`。首次更新基带驱动后需重启设备完成枚举，再安装完整的 `out/drv/qcom-gnss` 驱动包。定位驱动同时提供 Windows 原生 GNSS 接口和 NMEA COM 串口；串口号可在设备管理器的“端口”中查看，当前实机为 `COM3`。

在 Windows 设置中启用定位并允许应用访问位置后，使用 Windows 定位 API 的应用可通过系统定位服务获取位置。系统可能选择 Wi-Fi 等其他位置来源；验证卫星定位需检查 GNSS 原生会话结果。支持 NMEA 的软件可连接对应 COM 端口，设置 `115200`、`8N1`、无流控，读取 GGA、RMC、VTG、GSA 和各星座 GSV。驱动适配高通的新旧卫星报告格式，合并同一卫星的多个频点并保留最强信号，由真实的位置和卫星报告生成标准 NMEA。

没有有效卫星定位时，NMEA 输出 GGA 定位质量 `0` 和 RMC 状态 `V`。卫星列表可能包含星历预测的卫星；是否收到信号需看 GSV 信号强度，是否参与定位需看 GSA 卫星列表。首次定位应在天空无遮挡处实测。

解析和 NMEA 检查通过 `src/qcom-gnss/tests/build.cmd` 在开发机运行。
