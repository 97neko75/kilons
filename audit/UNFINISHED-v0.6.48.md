# kilons v0.6.48 未完成事项审查与规划

清单记录源码中的实现边界和待复核领域。条目数量不能换算为 POSIX 完成率。证据链接指向源码或说明，验收项为后续工作目标。

## 统计

共 59 项，删除 8 个废弃文件。

| 分类 | 数量 |
| --- | ---: |
| 已有但有限 | 39 |
| 尚未提供 | 9 |
| 待验证 | 9 |
| 设计边界 | 2 |

排除设计边界后的优先级分布

| 优先级 | 数量 | 含义 |
| --- | ---: | --- |
| P0 | 7 | 优先验证启动、数据和长时间运行 |
| P1 | 38 | 主要功能扩展或平台接入 |
| P2 | 12 | 按使用需求扩展 |

## 本次范围

v0.6.48 累积图形、桌面与包管理的目标移植和测试扩展。本表保留仍需扩展或验证的历史事项。

## 逐项清单

### 0.6.24

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| BOOT-01 · 启动 · 安装后 BIOS 与 UEFI 独立启动 | 待验证 / P0 | [tests/qemu_install_test.py](../tests/qemu_install_test.py#L45) | 在隔离磁盘上覆盖安装、移除光盘、断电重启、UEFI 变量丢失及多磁盘选择，修复失败路径。 | QEMU BIOS/UEFI 各在 ATA、AHCI、NVMe 上完成安装和独立启动，保留串口日志。 |
| BOOT-02 · 启动 · 损坏启动介质与根分区恢复 | 待验证 / P0 | [kernel/core/main.c](../kernel/core/main.c#L246) | 扩展损坏超级块、根分区标识、模块缺失和错误路径测试，明确救援提示。 | 对损坏镜像逐项验证拒绝写入或进入可用救援路径，无静默回退。 |
| FS-01 · 存储 · KILOFS 卷容量上限 | 已有但有限 / P1 | [kernel/include/kilons/kilofs.h](../kernel/include/kilons/kilofs.h#L8) | 调整块组元数据与缓存布局，设计兼容的卷格式升级和离线扩容。 | 超过 128 MiB 的卷完成分配、写入、截断、检查和重挂载。 |
| FS-03 · 存储 · 通用在线分区管理 | 尚未提供 / P1 | [README.md](../README.md#L136) | 增加分区查看、创建、删除与操作前预览，保护已挂载和启动分区。 | 临时磁盘上的 GPT/MBR 操作可复查，错误和中断不会覆盖原盘。 |
| FS-04 · 存储 · 附加 KILOFS 挂载的写入与生命周期 | 已有但有限 / P1 | [kernel/filesystem/vfs/vfs.c](../kernel/filesystem/vfs/vfs.c#L905) | 现可附加两个独立的只读 KILOFS 实例。扩展每挂载实例的可写状态与同步。 | 多个可写卷独立写入、卸载和重挂载，忙目录及打开描述符正确处理。 |
| FS-05 · 存储 · 非日志 KILOFS 写入顺序与断电恢复 | 待验证 / P0 | [kernel/include/kilons/kilofs.h](../kernel/include/kilons/kilofs.h#L9) | 扩展逐写入点故障注入和写缓存 flush 验证，维持非日志设计。 | 空间耗尽、稀疏文件、截断、目录变更和 fsck 修复在每个中断点有明确结果。 |
| IO-01 · 设备 · AHCI 单命令队列与轮询 | 已有但有限 / P1 | [kernel/devices/ahci.c](../kernel/devices/ahci.c#L7) | 引入多命令队列、中断完成及 DMA 资源生命周期管理。 | 多并发读写、超时和重置测试通过，数据校验无误。 |
| IO-02 · 设备 · NVMe 单命令队列与页大小限制 | 已有但有限 / P1 | [kernel/devices/nvme.c](../kernel/devices/nvme.c#L9) | 增加队列深度、中断、命名空间枚举和控制器复位处理。 | 多命名空间及并行 I/O 下通过故障注入和磁盘校验。 |
| QA-01 · 测试 · 长期运行和存储恢复 | 待验证 / P0 | [tests/kilofs_soak.py](../tests/kilofs_soak.py#L19) | 在独立磁盘镜像和客机运行长时间读写、重启及空间耗尽测试。 | 记录持续时间、操作数、校验和及 fsck 结果。 |

### 0.6.25

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| NET-02 · 网络 · IPv6 路由容量与源地址选择 | 已有但有限 / P1 | [kernel/net/ipv6.c](../kernel/net/ipv6.c#L216) | 已支持最多 4 个默认路由器和 8 个通告前缀，按路由器偏好、邻居状态和有效期选择。继续验证路由切换和源地址选择的完整标准行为。 | 多个 RA、前缀过期、路由撤回和优先级切换测试通过，并在真实客机网络验证。 |
| NET-03 · 网络 · DHCPv6 | 尚未提供 / P1 | [RELEASE-0.6.22.md](../RELEASE-0.6.22.md#L52) | 按目标网络需求实现 DHCPv6 客户端、租约和 DNS 配置。 | 本地 DHCPv6 对端验证获取、续租、过期和重启。 |
| NET-04 · 网络 · IPv6 分片重组 | 尚未提供 / P1 | [kernel/net/ipv6.c](../kernel/net/ipv6.c#L484) | 实现有容量和超时限制的重组，拒绝重叠及非法分片。 | 乱序、丢失、重叠和资源耗尽测试通过。 |
| NET-05 · 网络 · IPv6 DNS 传输 | 尚未提供 / P1 | [RELEASE-0.6.22.md](../RELEASE-0.6.22.md#L52) | 允许经 IPv6 DNS 服务器使用 UDP 和 TCP，保留现有 IPv4 查询。 | 本地 IPv6 DNS 对端验证 A、AAAA、超时和 TCP 回退。 |
| NET-06 · 网络 · DNS 多地址与缓存 | 已有但有限 / P1 | [kernel/net/dns.c](../kernel/net/dns.c#L27) | 已加入正答案及带 SOA 的负答案 TTL 缓存。继续支持每次返回多条 A/AAAA 记录和搜索域策略。 | 多记录、CNAME、TTL 到期及截断回退测试通过。 |
| NET-07 · 网络 · 反向名称解析 | 已有但有限 / P2 | [ports/musl-kilons/src/resolver.c](../ports/musl-kilons/src/resolver.c#L23) | 已接入 IPv4/IPv6 PTR 和 getnameinfo，继续验证客机反向解析、超时与无记录行为。 | IPv4、IPv6 PTR、无记录和超时路径通过。 |
| NET-08 · 网络 · TCP 并发连接和缓冲区上限 | 已有但有限 / P1 | [kernel/net/tcp.c](../kernel/net/tcp.c#L5) | 改为按需分配连接和缓冲，保留限额与回收机制，验证拥塞行为。 | 多连接、丢包、乱序、长连接及内存压力下传输正确。 |
| NET-09 · 网络 · 应用组播成员管理 | 尚未提供 / P2 | [RELEASE-0.6.22.md](../RELEASE-0.6.22.md#L52) | 实现 IPv4/IPv6 组播加入、离开和协议状态，按接口维护成员。 | 多进程加入离开、收包过滤及接口切换测试通过。 |
| NET-10 · 设备 · virtio-net 与更多网卡 | 尚未提供 / P1 | [kernel/core/main.c](../kernel/core/main.c#L147) | 增加 virtio-net 探测、队列和中断，按需求扩展实体网卡。 | QEMU virtio-net 下 DHCP、DNS、TCP 和丢包测试通过。 |
| NET-11 · 网络 · 客机与真实网络互操作 | 待验证 / P0 | [RELEASE-0.6.22.md](../RELEASE-0.6.22.md#L52) | 分别记录 IPv4/IPv6、NAT、桥接、MTU 与长时间丢包测试；无 IPv6 的网络标记为未覆盖。 | e1000、PCnet 的本地对端测试通过，VirtualBox 和物理网络结果单独记录。 |
| CMD-01 · 用户空间 · sudo 认证与策略 | 已有但有限 / P1 | [system/bin/sudo.c](../system/bin/sudo.c#L4) | 扩展策略解析和身份认证，审查默认授权、执行环境和审计。 | 允许和拒绝规则、认证失败、环境过滤及权限边界测试通过。 |
| CMD-02 · 网络 · HTTPS 客户端协议覆盖 | 已有但有限 / P1 | [system/bin/httptls.h](../system/bin/httptls.h#L143) | 扩展 TLS 版本、IP 地址证书验证、代理、超时和诊断；持续维护根证书。 | 外部 TLS 互操作、证书错误、超时和断流测试通过。 |
| CMD-03 · 用户空间 · 归档格式与命令选项扩展 | 已有但有限 / P2 | [system/bin/tar.c](../system/bin/tar.c#L5) | 按需求补充 PAX、硬链接和更多命令选项。 | 与外部 tar 工具交换归档并验证路径及元数据处理。 |
| CMD-04 · 系统管理 · 可写的通用用户挂载 | 已有但有限 / P1 | [kernel/filesystem/vfs/vfs.c](../kernel/filesystem/vfs/vfs.c#L905) | 扩展额外挂载的可写能力、同步和权限审查。 | 双卷写入、掉电和挂载引用生命周期测试通过。 |

### 0.6.26

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| VM-01 · 内存 · 物理内存管理上限 | 已有但有限 / P1 | [kernel/memory/physical.c](../kernel/memory/physical.c#L10) | 按固件内存图管理更大物理地址范围，测试保留区和高地址分配。 | 超过 1 GiB 的客机内存可用，分配回收与所有权检查通过。 |
| VM-02 · 内存 · 固定虚拟内存区域 | 已有但有限 / P1 | [kernel/include/kilons/vm.h](../kernel/include/kilons/vm.h#L19) | 已增加匿名映射范围和按需零页。继续引入可扩展虚拟地址区域管理，完善拆分和失败回滚。 | 超过现有限额的映射、拆分、保护和回收压力测试通过。 |
| QA-02 · 测试 · 多核内存与进程压力 | 待验证 / P0 | [tests/run_smp_topology_tests.sh](../tests/run_smp_topology_tests.sh#L12) | 在多种 CPU 拓扑下扩展进程退出、锁竞争、内存回收和异常路径测试。 | 多核重复运行无资源泄漏、死锁或数据损坏。 |

### 0.6.27

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| LIB-03 · 运行库 · 区域设置和排序范围 | 已有但有限 / P1 | [vendor/musl/src/locale/__lctrans.c](../vendor/musl/src/locale/__lctrans.c#L6) | 建立可安装的 locale 数据及区域排序、数字和时间处理。 | 多个 locale 的排序、格式化和线程局部设置通过行为测试。 |
| LIB-04 · 工具链 · 原生 C++ 编译器 | 尚未提供 / P1 | [ports/tinycc/KILONS.md](../ports/tinycc/KILONS.md#L23) | 移植原生 C++ 编译工具链，接入汇编、链接、头文件和目标库。 | 在 kilons 客机内编译并运行跨多个翻译单元的 C++ 程序。 |
| SH-01 · Shell · pksh 脚本与管道固定上限 | 已有但有限 / P2 | [system/shell/script.c](../system/shell/script.c#L24) | 按需分配语法树与管道，覆盖长脚本、嵌套和错误释放。 | 超过旧限制的合法脚本运行正确，资源不足时给出诊断。 |

### 0.6.28

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| GPU-01 · 图形 · GLES2 子集与着色器能力 | 已有但有限 / P1 | [ports/gles2/README.md](../ports/gles2/README.md#L116) | 补齐所需 GLSL、纹理和渲染状态，加入标准兼容性测试。 | 目标应用着色器编译、FBO、纹理和绘制结果通过测试。 |

### 0.6.29

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| GPU-03 · 图形 · 实体 GPU 驱动 | 尚未提供 / P2 | [README.md](../README.md#L306) | 按硬件目标选择驱动和固件，建立显示、内存及命令提交接口。 | 选定实体设备通过模式设置、绘制和重启测试。 |
| TOOL-01 · 工具链 · 原生用户命令行为审查 | 已有但有限 / P2 | [tests/native_tools_test.py](../tests/native_tools_test.py#L1) | 按实际用途扩展工具，并继续核对边界、参数及退出码。 | 临时目录、管道、权限及错误路径测试覆盖所选命令。 |

### 0.6.30

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| GUI-05 · 桌面 · Wayland 客户端与尺寸边界 | 已有但有限 / P2 | [system/gui/wayland_server.h](../system/gui/wayland_server.h#L12) | 客户端输入缓冲按需分配，继续扩展协议覆盖及客机负载测试。 | 多客户端、窗口缩放、断开和资源耗尽测试通过。 |
| GPU-02 · 图形 · virgl 多会话资源隔离 | 已有但有限 / P2 | [kernel/devices/virtio_gpu.c](../kernel/devices/virtio_gpu.c#L306) | 已有 8 会话及资源命名空间。验证设备故障恢复、资源压力与真实多客户端绘制。 | 两个图形客户端并行运行，关闭或崩溃后不泄漏。 |
| BUS-01 · 桌面 · 会话总线资源上限 | 已有但有限 / P2 | [system/services/session_bus.c](../system/services/session_bus.c#L72) | 已有按需扩展的消息缓冲。继续验证目标机背压、断线及内存压力。 | 大消息、多客户端和服务退出时行为可预测。 |

### 0.6.31

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| FS-06 · 存储 · 4Kn 与分区格式边界 | 已有但有限 / P1 | [kernel/devices/block.c](../kernel/devices/block.c#L258) | 已实现 4Kn 转换和 GPT 校验。继续实现扩展分区链及 4Kn 安装写入保护和客机验证。 | 4Kn 读写、备份 GPT 和冲突检查通过，扩展分区与安装经独立客机验证。 |

### 0.6.34

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| FS-02 · 存储 · FAT32 写入与恢复边界 | 已有但有限 / P1 | [kernel/filesystem/fat32_vfs.c](../kernel/filesystem/fat32_vfs.c#L316) | 已支持写入、截断、长名、双 FAT 更新和清洁卸载。继续验证外部工具互操作、断电及目录原子替换。 | 独立格式化工具和 fsck.fat 验证跨簇、故障及重挂载。 |
| CPU-01 · 调度 · 用户进程跨核调度 | 已有但有限 / P1 | [kernel/arch/amd64/ring3.c](../kernel/arch/amd64/ring3.c#L2586) | 独立地址空间可跨核调度；共享地址空间的线程仍限制为单核执行。实现远程停止和线程组退出协调。 | 共享地址空间线程并行、exec/exit 竞争与 TLB 压力测试通过。 |
| CPU-02 · 调度 · SMP 锁与 TLB 广播 | 已有但有限 / P1 | [kernel/arch/amd64/smp.c](../kernel/arch/amd64/smp.c#L103) | 已实现本地 APIC 定时抢占、同步 TLB IPI、FIFO 全局内核锁和内存分配器锁。进一步拆分 VFS、进程和设备锁。 | 多核进程和页映射压力测试通过，验证锁顺序与线程组生命周期。 |
| USB-01 · 设备 · USB HID 与集线器 | 已有但有限 / P2 | [kernel/devices/usb_hid.c](../kernel/devices/usb_hid.c#L144) | 支持报告描述符键盘与相对鼠标、报告 ID 和 xHCI 集线器路由。继续验证实体设备、更多 HID 用途及热插拔故障。 | 集线器键鼠客机测试通过，扩大设备矩阵并验证断开恢复。 |
| USB-02 · 设备 · USB 大容量存储与类别驱动 | 已有但有限 / P2 | [kernel/devices/usb_msc.c](../kernel/devices/usb_msc.c#L121) | BOT 支持 512 和 4096 字节扇区，已接入集线器枚举。继续验证热拔插故障注入与 UAS。 | 客机 USB 磁盘读写、缓存刷新和热拔出故障注入测试通过。 |
| FS-07 · 存储 · exFAT 写入与 ISO9660 只读 | 已有但有限 / P1 | [kernel/filesystem/exfat_vfs.c](../kernel/filesystem/exfat_vfs.c#L195) | exFAT 已支持单 FAT 干净卷写入、位图分配、截断与重挂载。ISO9660 保持只读。继续验证外部 fsck、掉电和目录替换。 | 独立格式化工具验证写入、故障及重挂载，ISO9660 只读约束通过。 |

### 0.6.38

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| NET-01 · 网络 · 多网卡路由与设备上限 | 已有但有限 / P1 | [kernel/net/core.c](../kernel/net/core.c#L108) | 已提供每接口协议状态和最长前缀路由。继续验证路由切换、接口热插拔与同网段多接口。 | 双网卡路由切换、故障和接口重配置测试通过。 |
| LIB-99 · 运行库 · C++ 标准库行为覆盖 | 已有但有限 / P1 | [vendor/libstdcxx-kilons/units.json](../vendor/libstdcxx-kilons/units.json#L389) | 已构建 GCC 14.2 libstdc++ 和 libsupc++ 静态库。扩展各标准库组件的行为、区域设置及跨 DSO 异常测试。 | 标准库测试集与跨库异常传播测试通过。 |
| AUDIO-01 · 设备 · 音频硬件覆盖 | 已有但有限 / P2 | [kernel/devices/ac97.c](../kernel/devices/ac97.c#L437) | 已支持多个 AC97 控制器及用户态 PCM 混音。继续扩展 HDA、USB 音频和设备错误恢复。 | 多设备录放、热拔插和长期负载测试通过。 |

### 0.6.42

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| LIB-01 · 运行库 · 动态链接器兼容边界 | 已有但有限 / P1 | [include/elf_relr.h](../include/elf_relr.h#L10) | 启动依赖图由内核映射并立即重定位，运行时支持 dlopen、符号版本、RELR 和动态 TLS。继续验证复杂依赖、卸载与资源耗尽。当前不支持延迟绑定和 IFUNC。 | 多线程 DSO、符号版本冲突、循环依赖与卸载行为测试通过。 |
| LIB-02 · 运行库 · 动态加载器资源限制 | 已有但有限 / P1 | [ports/musl-kilons/src/dlfcn.c](../ports/musl-kilons/src/dlfcn.c#L27) | 独立库对象和依赖表按需分配。继续扩展每库映射范围并验证资源耗尽回滚。 | 加载超过旧上限的独立库、依赖释放及故障回滚测试通过。 |
| LIB-06 · 标准接口 · POSIX 入口与行为覆盖差距 | 待验证 / P1 | [tools/posix2024-audit/recheck.py](../tools/posix2024-audit/recheck.py#L57) | 基础清单 1018 项通过声明链接或宏检查。可选项按 XSI 或 POSIX 命名空间分别核查。继续验证返回值、竞争、取消和资源回收。 | 入口 CSV 与行为测试分别报告，所有回退逐项列出。 |
| MUSL-01 · 运行库 · musl 原生 ABI 行为验证 | 待验证 / P0 | [ports/musl-kilons/src/syscall.c](../ports/musl-kilons/src/syscall.c#L100) | 已生成静态及动态 musl，运行时库和启动依赖在客机验证。继续逐项核对系统接口和边界行为。 | 扩展跨 DSO、线程、故障和信号的行为回归。 |
| TCC-01 · 工具链 · TinyCC 编译完整 musl | 已有但有限 / P1 | [tools/tcc/audit-musl.py](../tools/tcc/audit-musl.py#L15) | 原生 TinyCC 已能自举并链接动态程序和共享库。1315 个 musl C 翻译单元中 1247 个编译通过，68 个复数相关单元失败。补齐 C99 复数类型、算术及 AMD64 ABI，完成全库链接与自举。 | make check-tcc-musl 全部通过，随后用原生 TinyCC 构建并运行完整静态及动态 musl，验证自举产物。 |
| POSIX-01 · 标准接口 · 可选实时与数据库接口 | 已有但有限 / P1 | [vendor/musl/src/thread/pthread_mutexattr_setprotocol.c](../vendor/musl/src/thread/pthread_mutexattr_setprotocol.c#L23) | 优先级保护当前返回 ENOTSUP，类型化内存与 ndbm 尚未提供。需要独立实现和行为验证。 | 可选能力报告与实现一致，按启用的选项组运行行为测试。 |

### 0.6.48

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| GUI-01 · 桌面 · 目标 Qt 6 运行库与 SDK 的完整验证 | 已有但有限 / P1 | [tests/qemu_qt_test.py](../tests/qemu_qt_test.py#L46) | Qt 6.8.2 原生静态 Widgets 和 OpenGL ES 子集已在 QEMU 验证。继续移植 Qt Quick、DBus 与动态插件。 | 原生 Qt 模块和插件在客机完成输入和剪贴板测试。 |
| GUI-02 · 桌面 · 原生 Xwayland | 已有但有限 / P1 | [system/gui/xwayland_wm.c](../system/gui/xwayland_wm.c#L21) | Xwayland rootless 会话和窗口管理与真实宿主 Xwayland 已测试。目标平台的 Xwayland 程序及依赖尚未完成移植。构建目标 Xwayland、依赖和配套协议库。 | 目标客机运行 X11 应用，验证输入、窗口和退出。 |
| GUI-03 · 桌面 · 原生 KWin 与 Plasma 会话 | 尚未提供 / P1 | [ports/kde6/CMakeLists.txt](../ports/kde6/CMakeLists.txt#L27) | KF6 会话设置程序使用真实 KF6 API，宿主验证通过。移植 KF6、KWin、Plasma 及所需运行时和插件。 | 客机登录后可启动 Plasma、应用和设置，退出后资源正确回收。 |
| GUI-04 · 图形 · EGL 与 Qt 图形集成 | 已有但有限 / P1 | [ports/egl/egl.c](../ports/egl/egl.c#L253)、[tests/qemu_qt_gl_test.py](../tests/qemu_qt_gl_test.py#L35) | 原生 EGL 子集和 virgl 渲染路径已提供。Qt OpenGL ES 离屏帧缓冲和窗口绘制已在客机验证。继续扩展共享上下文、OpenGL 一致性和 Qt Quick。 | 目标 Qt Quick 与 OpenGL 窗口持续绘制、调整大小和退出。 |
| QA-03 · 测试 · Qt 与 KDE 的目标机验证 | 待验证 / P1 | [tests/qemu_qt_test.py](../tests/qemu_qt_test.py#L44) | check-qt-guest 验证目标 Qt Widgets、字体、键盘和剪贴板。check-qt-gl-guest 验证 virgl 上的 Qt OpenGL ES 帧缓冲和绘制。继续覆盖 Qt Quick 和 KDE 会话恢复。 | 目标镜像运行 Qt/KF6 程序并验证输入、剪贴板和故障恢复。 |
| PKG-01 · 包管理 · Portage 客机运行环境 | 已有但有限 / P1 | [ports/portage/check.py](../ports/portage/check.py#L67) | 宿主离线依赖解析和原生 ELF 构建已实现。继续移植 Python、Bash、原生合并及仓库同步。 | 在 kilons 客机内解析、编译、合并、升级并卸载测试软件包。 |

### 按需

| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |
| --- | --- | --- | --- | --- |
| DESIGN-01 · 设计边界 · KILOFS 非日志设计 | 设计边界 / P2 | [kernel/include/kilons/kilofs.h](../kernel/include/kilons/kilofs.h#L9) | 维持非日志设计，参考块组与位图设计完善恢复；不列入待移植日志功能。 | 文档、格式和恢复测试与非日志设计一致。 |
| DESIGN-02 · 设计边界 · 不提供 Linux 私有 ABI 兼容 | 设计边界 / P2 | [kernel/include/kilons/kerrno.h](../kernel/include/kilons/kerrno.h#L3) | 保持 POSIX 用户接口和 kilons 自身内核 ABI，第三方软件通过移植适配。 | 新增移植不依赖 Linux 私有系统调用编号。 |

## 已删除的废弃文件

| 文件 | 原因 |
| --- | --- |
| kernel/filesystem/iso9660.c | 未被现有构建和启动链使用的旧 ISO9660 读取器；Limine 加载 KILOFS 模块。 |
| kernel/include/kilons/iso9660.h | 仅供已删除的旧 ISO9660 读取器使用。 |
| kernel/filesystem/fat32.c | 旧直连 ATA 的 FAT32 控制台实现；保留现用块设备 FAT32 VFS。 |
| kernel/include/kilons/fat32.h | 旧直连 ATA 的 FAT32 接口；保留 fat32_vfs.h。 |
| tests/iso-hello.txt | 旧 ISO 示例文件；无运行时消费者。 |
| tests/qemu_kilofs_smoke.sh | 旧启动提示符的独立脚本；现用 qemu_core_test.py。 |
| tests/qemu_p0_smoke.sh | 旧启动提示符的独立脚本；现用 qemu_core_test.py --diagnostic。 |
| tests/qemu_smoke.sh | 旧的一行转发脚本；现用 make check-core-guest。 |

## 复查

在源码根目录执行

```bash
python3 tools/audit-unfinished.py --check
make -j4 check-core
make check-network-sanitize
make check-install
```

具备 QEMU 和 xorriso 时执行客机测试

```bash
make check-core-guest
make check-install-guest
make check-storage-guest
make check-ipv6-guest
```

客机结果需在实际运行后记录。设计边界不计入待开发优先级。本表为人工审查条目，新增实现后应同时更新 JSON、生成报告并补充测试。
