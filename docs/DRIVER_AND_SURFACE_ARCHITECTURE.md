# XuOS 六层统一硬件驱动层与四端独立界面层架构规范 (`v0.63.0`)

> **驱动管理详细规划**：关于 `DeviceNode` 设备树、`DriverModule` 生命周期、多实例 `ClassOps`、真实 IRQ 分发与 `DriverHost` 能力隔离的完整设计，请参见 [DRIVER_MANAGEMENT_ARCHITECTURE.md](file:///Users/dmy/work/xulang-org/xuos/docs/DRIVER_MANAGEMENT_ARCHITECTURE.md)。
>
> **演进与发布剥离说明（P2/P3/P5/P7）**：`drivers/` 现包含 42 个 freestanding `.xu` 模块（含 `drivers/fs/v9p.xu`，`0` 处 `#hal` 逆向依赖）；`surfaces/*` 仅保留在开发/自检及用户态形态协商路径，x86_64/ARM64/ESP32-P4 三平台 Release 内核构建均已通过 `kconfig/diag_off.xu` 与 `shell/diag_stub.xu` 完全剥离 `surfaces/*` 与模拟固件夹具（由 `scripts/check_layering.py` 强制门禁）。

## 1. 架构设计目标

为支撑 XuOS 从微控制器与工业面板（`ESP32-P4`、`RV32`、`Cortex-M4`）、移动终端（`ARM64` 触控手机/平板）、桌面工作站（`x86_64` / `ARM64` / `RISC-V` / `LoongArch64`）到云服务器（无头高吞吐节点）的全谱系演进，系统严格采用 **六层单向依赖架构**：

1. **硬件驱动与 CPU/MMU 基座彻底解耦**：`hal/` 仅聚焦指令集、中断控制器、页表/物理帧与协议栈基座；所有总线枚举、资源校验、DMA/IRQ/电源/时钟/OPP/SR-IOV/CXL/UFSHCI/NVMe-ZNS/VirtIO-FS/VirtIO-Vsock/VirtIO-IOMMU/VirtIO-Crypto 拓扑与外设驱动独立成层至 `drivers/`（共 41 个零堆 freestanding `.xu` 模块，含 37 个统一外设/总线/VirtIO 驱动子模块与 4 个 XuDF 管理模块，`0` 处 `#hal` 导入），通过跨架构零堆模型 `#xuos/drivers` 统一管理 7 类总线、11 类设备、电源拓扑树（`D0..D3`）、DMA 描述符环、IRQ 路由域、BAR/MMIO 非重叠孔径校验、跨外设 `DMA-BUF` 单调同步围栏、零堆 **IOMMU / ARM SMMUv3 / RISC-V IOPMP / MCU MPU-DMA 地址隔离域**、**多队列 MSI-X SMP CPU 亲和性负载均衡**、**CRC-32C 密封设备休眠寄存器快照（`D0→D3off→D0` 无损恢复）与 64 页 IOMMU DMA 脏页位图追踪**、**8 通道 DMA 带宽令牌桶 QoS 治理、四级热节流与硬件看门狗故障隔离（`qos_telemetry.xu`）**、**8 路父子时钟/复位门控树、PCIe AER / ECC 内存 RAS 故障隔离与 A/B 双槽 CRC 原子固件守卫（`clk_ras.xu`）**、**8 域 DVFS OPP 能效调频治理器与 4 通道硬件 PMU 溢出自动降频自愈（`pmu_opp.xu`）**、**8-PF / 16-VF PCIe SR-IOV 4 KiB 非重叠 BAR 孔径切分、ACS 点对点隔离与单 VF FLR 复位隔离（`pcie_sriov.xu`）**、**CXL 3.0 Type-3 内存扩展器（`cxl_mem.xu`）**、**UFS 4.0 多循环队列与防重放存储控制器（`ufshci_mcq.xu`）**、**NVMe 2.0 分区命名空间控制器（`nvme_zns.xu`）**，以及 **VirtIO 1.2 共享内存文件系统 DAX 控制器（`virtio_fs.xu`：4 挂载实例 × 16 共享内存 DAX 缓存窗口、2 的幂对齐非重叠 BAR 校验、`lookup_gen` 代数防陈旧竞态、`RO/RW/DIRTY_PINNED` 引用计数写脏冲刷状态机与零拷贝批量 `FUSE_FORGET` 队列）**，以及 **VirtIO 1.2 主客体零网络配置套接字控制器（`virtio_vsock.xu`：4 传输实例 × 16 并发连接、`rx`/`tx`/`event` 3 条标准虚拟队列、`HOST=2`/`GUEST>=3`/`LOOPBACK=1` CID 路由校验、零拷贝单调单向窗口流控 `buf_alloc`/`fwd_cnt` 与传输热重置迁移批量断连）**，以及 **VirtIO 1.2 虚拟输入输出内存管理单元控制器（`virtio_iommu.xu`：`VIRTIO_ID_IOMMU=23`、4 实例 × 8 端点 `ATTACH`/`DETACH` 域绑定、16 槽 4 KiB 页对齐非重叠 `MAP`/`UNMAP`、MSI 门铃 `[0xFEE00000..0xFEF00000)` 与零页保留区拦截、禁止直通 `bypass_allowed=false` 闭锁守卫与故障事件环）**，并通过 `XuCore` 零拷贝能力句柄绑定（`Vmo` + `XuChannel` + `XuRing` SQPOLL）。
2. **四大平台独立界面层互不耦合**：嵌入式版、手机端、电脑版、服务器版各自拥有独立的目录、状态机、输入交互范式与显存预算策略，**四大子模块之间严格零交叉导入**，统一且仅通过 `#xuos/surfaces` 合成契约实现自适应协商、跨形态无损会话流转、**8 项层级上下文弹出菜单边缘翻转仲裁器（`SurfaceContextMenu`：根菜单上翻、子菜单右界自动左翻与跳过禁用项键盘遍历）与 Q8.8 定点惯性动量滚动及橡皮筋回弹物理引擎（`SurfaceScrollMomentum`：指数摩擦衰减、越界橡皮筋限幅回弹与触控按下即时急停、无头服务器严格 fail-closed 拒绝）**、16 节点空间与线性键盘焦点环及模态焦点陷阱仲裁器（`SurfaceFocusRing`：Tab/Shift+Tab `tab_index` 循环、四向曼哈顿加权几何寻路与 `modal_trap_group` 模态组锁定）与悬停延时视口边缘自动翻转提示框叠加层（`SurfaceTooltipOverlay`：`hover_delay_ms` 防抖触发、锚点翻转与安全区内边距裁剪、无头服务器严格 fail-closed 拒绝）**、8 槽全局快捷键和弦防冲突路由表（`SurfaceShortcutMap`：`CTRL/ALT/SHIFT/SUPER` 修饰键校验、系统保留热键拦截与重复和弦拒绝）与异形屏刘海/圆角/软键盘动态安全区边距契约（`SurfaceSafeInset`：物理镂空与键盘抬起联动裁剪、无头服务器严格 fail-closed 拒绝）**、8 槽优先级免打扰与锁屏脱敏通知横幅队列（`SurfaceNotificationToast`）与五档千分比磁吸双窗格分屏布局（`SurfaceSplitLayout`）、能力隔离 MIME 跨应用拖拽仲裁器与四角磁吸画中画视口、防误触多指手势识别器与 8 槽候选词栏、MIME 剪贴板守卫与硬件光标平面、音频焦点闪避与遮挡裁剪、触觉包络与防截屏 DRM 守卫、HDR10 PQ 色调映射与 8 平面硬件叠加栈、脏矩形合并与自适应 VRR、语义无障碍树、HiDPI 缩放及 CRC-32C 密封快照恢复。

## 2. 六层目录拓扑与职责边界

```text
xuos/
├── arch/{x86_64,arm64,esp32p4,qemu32,embedded}/   # [Layer 0] 架构引导、链接脚本、异常入口与板级启动
├── hal/{cpu,mm,fs,net}/                           # [Layer 1] 核心硬件抽象：CPU/SMP、PMM/VMM/Slab、VFS 与网络协议栈
├── drivers/                                       # [Layer 2] 统一硬件驱动层（42 个 freestanding 零堆模块，0 #hal 导入）
│   ├── mod.xu                                     #   @xuos/drivers：跨架构零堆注册表、热插拔生命周期与能力绑定
│   ├── devmgr.xu                                  #   统一设备树（DeviceNode）、驱动生命周期回调（probe/remove/suspend/resume/reset/irq）与真实 IRQ 分发
│   ├── class_ops.xu                               #   多实例设备类接口（Block/Net/Display/Input/Audio/Rng/Char）与故障隔离守卫
│   ├── drvhost.xu                                 #   DriverHost 能力隔离边界、心跳看门狗与退避自愈重启
│   ├── power_match.xu                             #   父子电源拓扑树（D0..D3）、PCI/VirtIO/DTB 自动匹配与孔径防冲突校验
│   ├── dma_fence.xu                               #   跨外设零拷贝 DMA-BUF 单调同步时间线与隐式/显式围栏
│   ├── iommu_msix.xu                              #   零堆 IOMMU/SMMU/IOPMP DMA IOVA 隔离域与多队列 MSI-X SMP 亲和路由
│   ├── suspend_dirty.xu                           #   CRC-32C 设备休眠寄存器快照与 64 页 IOMMU DMA 脏页位图追踪
│   ├── qos_telemetry.xu                           #   DMA 带宽令牌桶 QoS 治理、四级热节流与硬件看门狗故障隔离
│   ├── clk_ras.xu                                 #   父子时钟/复位门控树、PCIe AER/ECC RAS 隔离与双槽原子固件守卫
│   ├── pmu_opp.xu                                 #   DVFS OPP 能效调频治理器（schedutil）与 4 通道硬件 PMU 溢出降频（v0.40.0）
│   ├── pcie_sriov.xu                              #   PCIe SR-IOV PF/VF BAR 切分、ACS P2P 隔离与单 VF FLR 故障收敛（v0.41.0）
│   ├── cxl_mem.xu                                 #   CXL 3.0 Type-3 HDM 多路交织解码、毒化隔离擦洗与 DCD 动态容量（v0.42.0）
│   ├── ufshci_mcq.xu                              #   UFS 4.0 8 队列 64 槽 MCQ 环形调度、UniPro Hibern8 与 RPMB 防重放（v0.43.0）
│   ├── nvme_zns.xu                                #   NVMe 2.0 ZNS 顺序写分区状态机、原子 Zone Append 与磨损追踪（v0.44.0）
│   ├── virtio_fs.xu                               #   VirtIO 1.2 FS DAX 共享内存窗口映射、代数校验与批量 FORGET（v0.45.0）
│   ├── virtio_vsock.xu                            #   VirtIO 1.2 Vsock 主客体 CID 路由、流控窗口与热重置断连（v0.46.0）
│   ├── virtio_iommu.xu                            #   VirtIO 1.2 IOMMU 端点域绑定、保留区保护与原子解映射（v0.47.0）
│   ├── virtio_crypto.xu                           #   VirtIO 1.2 Crypto 16 会话加速环、密钥销毁清零与防重放守卫（v0.48.0）
│   ├── virtio_mem.xu                              #   VirtIO 1.2 Mem 64 块动态内存热插拔与 DMA 钉住防拔出守卫（v0.49.0）
│   ├── virtio_pmem.xu                             #   VirtIO 1.2 PMEM DAX 持久内存区域与异步 req_vq 刷写守卫（v0.50.0）
│   ├── virtio_snd.xu                              #   VirtIO 1.2 SND 四队列全双工 PCM、插孔热插拔与声道映射控制器（v0.51.0）
│   ├── virtio_gpio.xu                             #   VirtIO 1.2 GPIO 4x32 引脚方向/电平/单次布防边沿电平中断控制器（v0.52.0）
│   ├── virtio_i2c.xu                              #   VirtIO 1.2 I2C 4x8 7-bit 从机多段 Repeated-Start/FAIL_NEXT 适配器（v0.53.0）
│   ├── virtio_can.xu                              #   VirtIO 1.3 CAN 4x8 硬件验收滤波、CAN-FD 64B 与 TEC>=256 Bus-Off 隔离控制器（v0.54.0）
│   ├── virtio_spi.xu                              #   VirtIO 1.3 SPI 4x4 主控制器（Single/Dual/Quad/Octal、8/16/32b、JEDEC RDID 与参数闭锁，v0.55.0）
│   ├── virtio_rtc.xu                              #   VirtIO 1.3/1.4 RTC 4x5 时钟域、闰秒平滑、ARM_VCT/X86_TSC 交叉时间戳与闹钟队列（v0.56.0）
│   ├── virtio_scmi.xu                             #   VirtIO 1.2 SCMI 系统控制与管理接口（VIRTIO_ID_SCMI=32，ARM DEN0056 7 协议、cmdq/eventq 与 P2A 异步通知，v0.57.0）
│   ├── bus/                                       #   总线与主控：pci.xu, xhci.xu, board_x64.xu
│   ├── storage/                                   #   块与闪存驱动：blk.xu, nvme.xu, ahci.xu
│   ├── display/                                   #   显示扫描驱动：fb.xu, vgpu.xu, font.xu
│   ├── input/                                     #   输入与传感器：input.xu
│   ├── net/                                       #   网卡与射频协处理：virtio_net.xu（联动 ESP32-C5 SDIO ESSL XUNP）
│   ├── audio/                                     #   音频编解码：audio.xu
│   ├── entropy/                                   #   硬件熵源与密码加速：rng.xu
│   └── fs/                                        #   主机共享文件系统：v9p.xu（9P2000.L）
├── xkernel/ & proc/                               # [Layer 3] XuCore 能力微内核（Vmo/XuChannel/WaitSet/XuRing）与进程执行
├── surfaces/ & bridge/                            # [Layer 4] 多平台独立界面层 & 外部 OS 兼容桥接层
│   ├── mod.xu                                     #   @xuos/surfaces：形态协商、跨端拖拽仲裁、磁吸画中画视口与无损流转
│   ├── embedded_ui/mod.xu                         #   @xuos/surfaces/embedded_ui：嵌入式版（分条带双缓冲 DMA + 同域拖拽与紧凑画中画）
│   ├── mobile_ui/mod.xu                           #   @xuos/surfaces/mobile_ui：手机端（安全区四角磁吸/边缘半隐画中画与跨应用隔离拖拽）
│   ├── desktop_ui/mod.xu                          #   @xuos/surfaces/desktop_ui：电脑版（多窗口跨信任域拖拽能力剥离与桌面浮动画中画）
│   └── server_ui/mod.xu                           #   @xuos/surfaces/server_ui：服务器版（严格 0 字节显存 + 无头零拖拽与零画中画守卫）
└── apps/ & shell/                                 # [Layer 5] 原生 .xapp 应用包（manifest.xun `surfaces = [...]`）与诊断控制台
```

## 3. 统一硬件驱动层 (`#xuos/drivers`) 核心机制

- **七大总线与十一大设备类**：覆盖 `BUS_PLATFORM_MMIO`、`BUS_PCI_PCIE`、`BUS_VIRTIO`、`BUS_USB`、`BUS_SDIO_SPI_I2C`、`BUS_MIPI_DSI_CSI`、`BUS_VIRTUAL`，以及 `bus`、`storage`、`display`、`input`、`net`、`audio`、`entropy`、`serial`、`power`、`gpio_sensor`、`npu_crypto` 十一大类别位图。
- **自动总线探测与孔径防冲突 (`power_match.xu`)**：通过 `DriverMatchRule` 统一匹配 PCI Vendor/Device、VirtIO Subsystem 与 DTB/MMIO Compatible 标签，并在绑定前执行非重叠物理 BAR/MMIO/IOPORT 区间冲突拦截与热拔插自动回收。
- **跨设备零拷贝 DMA-BUF 同步围栏 (`dma_fence.xu`)**：为 GPU/显示扫描、存储控制器与射频/网卡协处理器提供单调递增 `DmaSyncTimeline` 与 `DmaFenceToken`，实现生产者→消费者跨驱动完成同步与故障驱动自动熔断。
- **零堆 IOMMU/SMMU/IOPMP DMA 地址隔离与多队列 MSI-X 亲和路由 (`iommu_msix.xu`)**：提供 4KiB 页对齐 `IommuDomain` / `IommuMapping` 非重叠 IOVA→PA 窗口与读写权限故障拦截，支持最多 8 队列 `MsixQueueGroup` SMP 核心亲和绑定。
- **CRC-32C 设备休眠快照与 64 页 IOMMU DMA 脏页位图追踪 (`suspend_dirty.xu`)**：通过 Castagnoli `CRC-32C` 密封外设寄存器快照，保障 `D0→D3off→D0` 断电休眠无损恢复，并追踪 256KiB 窗口的 4KiB DMA 写脏页。
- **DMA 带宽令牌桶 QoS 治理、四级热节流与硬件看门狗故障隔离 (`qos_telemetry.xu`)**：按 `REALTIME` / `INTERACTIVE` / `BULK_IO` 优先级实行每周期 DMA 配额准入与四级热状态节流，看门狗超时自动隔离并闭环自愈。
- **父子时钟/复位门控树、PCIe AER/ECC RAS 故障隔离与 A/B 双槽原子固件热激活 (`clk_ras.xu`)**：维护引用计数时钟门控与硬件复位时序，对 `CE` 触发擦洗预警、对 `UE` 立即复位关钟并隔离 DMA 环，对 `Slot A/B` 固件执行双槽 CRC 校验与严格防回滚。
- **DVFS OPP 能效点调频治理器与 4 通道硬件 PMU 性能监测 (`pmu_opp.xu`)**：通过 `DriverOppDomain` 校验每外设 4 档严格单调递增频率（`freq_khz`）、电压（`volt_mv`）与每周期皮焦能耗（`pj_per_cycle`），由零堆 `schedutil_select_opp` 依据千分比负载与热上限（`thermal_cap_idx`）决策最优 OPP；通过 `DriverPmuBank` 采集硬件停顿与延迟越界并自动降频自愈。
- **PCIe SR-IOV 虚拟化切分与单 VF FLR 隔离 (`pcie_sriov.xu`)**：支持 8-PF × 16-VF 4 KiB 对齐非重叠 BAR 孔径切分、ACS 点对点隔离与单 VF 函数级复位故障收敛。
- **CXL 3.0 Type-3 内存扩展器、HDM 多路交织与 DCD 动态容量 (`cxl_mem.xu`)**：支持 4 台 CXL Type-3 设备 × 4 路 256 MiB 对齐非重叠 HDM 解码器（`{1, 2, 4, 8}` 路交织与 `COMMIT/LOCK` 硬件锁定位）、16 槽 64B 缓存行介质毒化隔离列表与擦洗恢复，以及 DCD 动态容量区间热挂载与活跃 VMO 引用计数保护释放。
- **UFS 4.0 多循环队列（MCQ）、UniPro Hibern8 与 RPMB 防重放存储控制器 (`ufshci_mcq.xu`)**：支持 4 台 UFS 4.0 控制器（最高 HS-Gear5 双通道）× 8 条独立 64 槽硬件循环队列、MIPI UniPro `Hibern8` 链路电源门控与 OTP 单调写计数器 `RPMB` 防重放分区守卫。
- **NVMe 2.0 分区命名空间（ZNS）控制器 (`nvme_zns.xu`)**：支持 4 个 ZNS 命名空间 × 16 个顺序写必需分区、原子 `Zone Append` 写指针分配与分区 `Zone Reset` 磨损计数追踪。
- **VirtIO 1.2 共享内存文件系统 DAX 控制器 (`virtio_fs.xu`)**：支持 4 个 VirtIO-FS 挂载实例 × 16 个 2 的幂对齐非重叠共享内存 DAX 缓存窗口（最小 `2 MiB`）、`lookup_gen` 原子代数校验防陈旧映射、`RO` / `RW` / `DIRTY_PINNED` 引用计数写脏冲刷状态机、零拷贝 8 槽批量 `FUSE_FORGET` 队列以及休眠/故障围栏自动失效清理。
- **VirtIO 1.2 主客体零网络配置套接字控制器 (`virtio_vsock.xu`)**：支持 4 个 VirtIO-Vsock 传输端口 × 16 条 `VIRTIO_VSOCK_TYPE_STREAM` 流式连接、`rx`/`tx`/`event` 三队列拓扑、严格保留 CID 过滤与四元组唯一性校验、基于 `buf_alloc` 与单调 `fwd_cnt` 的确定性无丢包信用流控窗口，以及 `VIRTIO_VSOCK_EVENT_TRANSPORT_RESET` 热迁移连接批量失效自愈。
- **VirtIO 1.2 虚拟 IOMMU 控制器 (`virtio_iommu.xu`)**：支持 4 台 VirtIO-IOMMU 实例 × 8 个外设端点 `ATTACH`/`DETACH` 隔离域绑定、16 条 4 KiB 对齐非重叠 `MAP`/`UNMAP` 区间、零页与 MSI 门铃保留区硬件挖空拦截、拒绝半切映射的原子 `UNMAP` TLB 同步及严格禁止直通闭锁故障记录。
- **VirtIO 1.2 密码学硬件加速控制器 (`virtio_crypto.xu`)**：支持 4 台 `VIRTIO_ID_CRYPTO=20` 实例 × 16 个 AEAD/HASH/MAC 硬件密钥会话、`controlq` 与 `dataq` 双虚拟队列计费、拒绝未认证裸分组密码的闭锁校验、单调递增 64 位 Nonce 防重放守卫以及 `DESTROY_SESSION` 时的 256 位密钥槽严格硬件清零与代数递增保护。
- **VirtIO 1.2 动态内存热插拔控制器 (`virtio_mem.xu`)**：支持 4 台 `VIRTIO_ID_MEM=24` 实例 × 64 个 2 的幂对齐物理内存块（`2 MiB..64 MiB`）、`guest-request` 虚拟队列 `PLUG`/`UNPLUG`/`UNPLUG_ALL`/`STATE` 状态机、低 1 MiB 保留区与 `requested_blocks` 配额越界故障闭合拦截，以及活跃 `dma_pinned_bitmap` 钉住内存块严格防热拔出守卫。
- **VirtIO 1.2 持久内存 DAX 刷写控制器 (`virtio_pmem.xu`)**：支持 4 台 `VIRTIO_ID_PMEM=27` 实例 × 64 个 2 的幂对齐 DAX 物理内存块（`2 MiB..64 MiB`）、`req_vq` `VIRTIO_PMEM_REQ_TYPE_FLUSH` 持久化屏障与单调 `flush_epoch`、只读冻结写拦截（`ro_frozen`）以及脏块未落盘防拔出闭锁守卫。
- **VirtIO 1.2 音频全双工与插孔/声道映射控制器 (`virtio_snd.xu`)**：支持 4 台 `VIRTIO_ID_SOUND=25` 实例 × 4 条全双工播放/录音 PCM 流、4 路 HDA 插孔热插拔与 4 组声道映射、`controlq`/`eventq`/`txq`/`rxq` 四队列状态机、原子 XRUN 越界守卫及活跃流防拔出闭锁守卫。
- **VirtIO 1.2 通用可编程输入输出控制器 (`virtio_gpio.xu`)**：支持 4 台 `VIRTIO_ID_GPIO=41` 实例 × 32 路命名 GPIO 引脚（共 128 路）、`requestq` 与 `eventq` 双队列状态机、输入态禁止写电平闭锁守卫，以及单次布防（armed-once）边沿/电平中断锁存与防重复布防校验。
- **VirtIO 1.2 I2C 总线适配器控制器 (`virtio_i2c.xu`)**：支持 4 台 `VIRTIO_ID_I2C_ADAPTER=34` 实例 × 8 个合法 7-bit 从机地址（`0x08..0x77`，闭锁拒绝 SMBus 保留地址 `0x00..0x07` 与 `0x78..0x7F`）、最多 8 段 Repeated-Start `requestq` 批处理、`VIRTIO_I2C_FLAGS_FAIL_NEXT` 原子链式中止传播及 `VIRTIO_I2C_F_ZERO_LENGTH_REQUEST` 零长请求协商守卫。
- **VirtIO 1.3 CAN 车载与工业控制总线控制器 (`virtio_can.xu`)**：支持 4 台 `VIRTIO_ID_CAN=36` 控制器实例（`can0..can3`）× 8 槽位 11/29-bit 硬件验收滤波器、Classic CAN `0..8 B` 与 CAN-FD `0..64 B`（严格闭锁拒绝 CAN-FD 携带 `RTR`）、`txq`/`rxq`/`controlq` 三队列状态机及 `TEC >= 256` 自动 Bus-Off 故障隔离。
- **VirtIO 1.3 SPI 串行外设接口主控制器 (`virtio_spi.xu`)**：支持 4 台 `VIRTIO_ID_SPI=45` 主控制器 × 4 路片选（`CS0..CS3`）、Single/Dual/Quad/Octal 线宽、8/16/32 位字长、JEDEC `RDID` 闪存探测及全双工/半双工参数越界闭锁拒绝。
- **VirtIO 1.3/1.4 实时时钟与硬件交叉时间戳控制器 (`virtio_rtc.xu`)**：支持 4 台 `VIRTIO_ID_CLOCK=17` 实例（`requestq=0`、`alarmq=1`、`VIRTIO_RTC_F_ALARM`）× 5 类标准时钟（`UTC`/`TAI`/`MONOTONIC`/`UTC_SMEARED`/`UTC_MAYBE_SMEARED`）、`NOON_LINEAR` 与 `UTC_SLS` 闰秒平滑、`ARM_VCT`/`X86_TSC` 硬件计数器交叉时间戳及单调闹钟布防/轮询闭锁守卫。
- **VirtIO 1.2 系统控制与管理接口控制器 (`virtio_scmi.xu`)**：支持 4 台 `VIRTIO_ID_SCMI=32` 实例（`cmdq=0`、`eventq=1`、`VIRTIO_SCMI_F_P2A_CHANNELS`、`VIRTIO_SCMI_F_SHARED_MEMORY`），完整覆盖 ARM DEN0056 32 位消息头与 7 大标准协议（`0x10` Base、`0x11` Power Domain、`0x12` System Power、`0x13` Performance DVFS 4×4 单调 OPP、`0x14` Clock 8 门控树、`0x15` Sensor 8 路毫摄氏度/微伏/微瓦/微安与温控跳变点、`0x16` Reset 4 域脉冲与显式断言、`0x17` Voltage 4 域微伏稳压与 P2A 异步通知闭锁守卫）。

## 4. 四大平台独立界面层 (`#xuos/surfaces/*`) 差异化设计

| 平台版本 | 独立模块 | 扫描传输与显存模型 | 核心交互范式、快捷键/安全区、通知/分屏、拖拽/画中画与色彩/VRR |
| :--- | :--- | :--- | :--- |
| **嵌入式版** | `#xuos/surfaces/embedded_ui` | `SCANOUT_STRIP_DMA`（`32` 行 RGB565/ARGB8888 双缓冲条带，480×320 仅占 `60 KiB` SRAM） | 面板功能键防冲突快捷键表与圆角表盘安全内边距、同域拖拽与紧凑画中画、掌径防误触滑动与警报闪避 |
| **手机端** | `#xuos/surfaces/mobile_ui` | `SCANOUT_SHARED_VMO_TRIPLE`（2.0x 高分屏 120Hz 三缓冲共享 `Vmo`） | 外接键盘全局和弦路由与刘海/手势条/软键盘联动安全区裁剪、锁屏脱敏通知与双窗格分屏、边缘半隐画中画 |
| **电脑版** | `#xuos/surfaces/desktop_ui` | `SCANOUT_SHARED_VMO_DIRTY_RECT`（双缓冲共享 `Vmo` + 脏矩形合成，支撑 `XuDesktop.xapp`） | 8 槽全局修饰键和弦防冲突路由（拦截系统保留热键）与菜单栏/Dock 工作区安全内边距、五档磁吸双窗格分屏 |
| **服务器版** | `#xuos/surfaces/server_ui` | `SCANOUT_RING_TELEMETRY`（强制 `vram_budget_kib = 0`，`0Hz` 零扫描零显存开销） | 守护进程自愈与 `DRAIN` 排空、`XuRing` SQPOLL 遥测、fail-closed 零快捷键绑定、零安全区视口、零分屏与零画中画守卫 |

## 5. `.xapp` 多端形态清单与运行时诊断

- **`manifest.xun` 形态声明与 CRC-32C 密封检查点**：`xkernel/xapp.xu` 校验 `surfaces = [...]` 兼容掩码；`SurfacePersistRecord` 采用 Castagnoli `CRC-32C`（`0x82F63B78`）对应用会话进度、焦点索引及 `SurfaceThemeTokens` 进行完整性密封，篡改或形态不兼容时严格 fail-closed 拒绝恢复。
- **Ring-0 / Ring-3 实时核验接口**：
  - Ring-0 `drvinfo` 与 `surfinfo`：实时输出驱动总线、孔径、DMA 时间线、IOMMU 隔离域、MSI-X 队列组、休眠快照、脏页位图、QoS 策略槽、热节流阶段、时钟门控、双槽固件对、DVFS OPP 能效域、PMU 溢出计数、SR-IOV PF 数、CXL 3.0 内存设备数、UFS 4.0 MCQ 控制器数、NVMe 2.0 ZNS 命名空间数、VirtIO 1.2 FS DAX 挂载数（`vfs_dax`）、VirtIO 1.2 Vsock 活跃传输实例数（`vsock`）、VirtIO 1.2 IOMMU 活跃实例数（`viommu`）、VirtIO 1.2 Crypto 活跃实例数（`vcrypto`）、VirtIO 1.2 Sound 活跃实例数（`vsnd`）、VirtIO 1.2 GPIO 活跃控制器数（`vgpio`）与 **VirtIO 1.2 SCMI 活跃实例数（`vscmi`）**，以及四端界面层 **8 节单开/多开手风琴折叠栈与零浮点定点数 HSV↔sRGB8888 拾色器及 WCAG 对比度评估器（`SurfaceAccordionStack` + `SurfaceColorPicker`，服务器无头严格 0 显存 fail-closed）** 自检状态。
  - Ring-3 零系统调用虚拟节点：`/proc/driver/{summary,iommu,suspend,telemetry,clk_ras,pmu_opp,pcie_sriov,cxl_mem,ufshci_mcq,nvme_zns,virtio_fs,virtio_vsock,virtio_iommu,virtio_crypto,virtio_mem,virtio_pmem,virtio_snd,virtio_gpio,virtio_i2c,virtio_can,virtio_spi,virtio_rtc,virtio_scmi}`、`/sys/class/drivers/{dma_fences,iommu_domains,dirty_pages,qos_throttling,clk_ras,pmu_opp,pcie_sriov,cxl_mem,ufshci_mcq,nvme_zns,virtio_fs,virtio_vsock,virtio_iommu,virtio_crypto,virtio_mem,virtio_pmem,virtio_snd,virtio_gpio,virtio_i2c,virtio_can,virtio_spi,virtio_rtc,virtio_scmi}` 与 `/sys/class/surfaces/{persist_theme,a11y_tree,compositor_damage,color_hdr,haptics_capture,audio_occlusion,clipboard_cursor,gesture_ime_cand,drag_drop_pip,split_notif_toast,shortcut_safe_inset,focus_ring_tooltip,context_menu_scroll,command_palette_popover,virtual_list_modal,tab_strip_undo,tree_breadcrumb,inspector_statusbar,datagrid_dock,timeline_carousel,kanban_gauge,stepper_sparkline,accordion_colorpicker}`。
