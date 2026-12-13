# GTOS 原生 x64 UEFI 启动

固件从 GPT 磁盘的 FAT32 系统分区读取 `EFI/BOOT/BOOTX64.EFI`。这个独立应用包含
GTOS ELF32 内核和四个启动模块，不需要 GRUB、外部配置或额外的内核文件。
内核仍是 32 位 x86，使用 Multiboot2 格式传递内存、ACPI、模块与 GOP 信息。
原有的 [BIOS/GRUB ISO](uefi-live.md) 是独立的启动选项。

## 先在虚拟机验证

在具备项目内核工具链的 Linux 环境执行。额外需要 Python 3、可输出 x64 COFF 的
Clang、lld-link、sgdisk 和 mtools。运行需要 QEMU x86_64 和一对匹配的
`OVMF_CODE.fd`、`OVMF_VARS.fd`。每个输出目录都必须是新目录。

```sh
make direct-efi DIRECT_EFI_PROFILE=qemu DIRECT_EFI_OUT=out/efi-vm
python3 tools/modern-pc.py out/efi-vm/GTOS-UEFI.raw --profile host --firmware /usr/share/OVMF
```

虚拟机使用 Q35、OVMF、TCG、8 核、PCIe NVMe、AHCI、xHCI 和标准 VGA 的 GOP。
启动盘只读，每次单独复制固件变量文件，未连接网络或物理盘。内存按需分配。
可用 `--profile compact` 测 8 GiB，`host` 测 64 GiB，`issue8` 测 16 GiB 和第二块显卡。
这些容量是测试条件，[问题 #8](https://github.com/awe0w0/GTOS/issues/8) 未报告内存容量。
TCG 使用 AMD 厂商标识，无法复刻 X670、具体 Ryzen、NVIDIA/AMD 显卡或 DP 链路。
当前高页分配器追踪到 36 位物理地址，1–3 GiB 留给原生进程虚拟区。配置内存不等于可分配内存。

```sh
python3 tests/direct_uefi_test.py
python3 tools/modern-pc.py out/efi-vm/GTOS-UEFI.raw --profile host --display none --test out/verify-host
python3 tools/modern-pc.py out/efi-vm/GTOS-UEFI.raw --profile issue8 --display none --test out/verify-dual
```

自动验证从 QMP 核对处理器、内存和 PCI 设备，检查交接与运行日志，获取 1920×1080
桌面，发送 M 键打开硬件监视器并比较画面。超时、仅有固件活动或仅看到加载器文字都算失败。
`qemu` 专用参数还启用 NVMe 读取、PAE 高页读写回收与 TCG 的 MTRR 兼容配置。
BSP 执行通用调度，另七核运行内核工作队列。

## 真机试启动

```sh
make direct-efi DIRECT_EFI_PROFILE=live DIRECT_EFI_OUT=out/efi-live
make direct-efi DIRECT_EFI_PROFILE=log DIRECT_EFI_OUT=out/efi-log
```

- 优先用 **live**。将这一版完整的 `EFI` 目录复制到专用空白 FAT32 U 盘根目录，
  在固件一次性启动菜单中选 U 盘的 UEFI 项。不要覆盖系统盘的 EFI 分区或现有引导器。
  也可在支持从文件启动的固件中选择 U 盘上的 `EFI/BOOT/BOOTX64.EFI`。
- 应用未经签名，要求固件允许执行该文件。Live 会话使用内存存储，断电丢失更改。
  真机包不启用虚拟机专用的 MTRR 重设或 NVMe 扫描。不要把 `qemu` 或 `test-high` 用于真机。
- 如遇黑屏，换用 **log** 单独试启动。交接前保留约 6 秒以拍摄 GOP 完整基址、行跨度、
  分辨率和内核入口。内核日志显示 `BOOT LOG PAUSED` 后按空格继续。
  当前键盘路径依赖 PS/2 或固件兼容支持，固件菜单能用 USB 键盘不保证内核也能用。
  有可用的 COM1 时可另收 115200 8N1。无串口时以屏幕照片和阶段号为准。
- 若没有画面，记录主板型号、BIOS、显卡、显示器所接端口、最后可见阶段、
  Above 4G Decoding 和 ReBAR 的当前值，以及同目录 `identity.json` 中的镜像摘要。
  可分别试独显和主板已有的视频输出，不必先更改固件设置。

## 定位黑屏

E10 表示 x64 应用开始，E20 表示内核和四个模块已就位，E30 表示即将交接。
E40 仅写入模拟器调试端口，表示固件启动服务已经退出。B01 表示真正进入 GTOS。
应用优先选择固件控制台的 GOP，无法使用时枚举其他输出，选择支持的直接 RGB 模式，
上限 1920×1080。若固定的 1 MiB 起始内核物理区域被占用，或没有兼容的 GOP 模式，
加载器显示停止原因后返回固件。低地址 GOP 可在内存初始化前注册应急画面。
4 GiB 以上的 GOP 在 PAE 启用后通过内核专用窗口访问，映射完成前不能在该屏幕显示内核异常。

```sh
make direct-efi DIRECT_EFI_PROFILE=test-high DIRECT_EFI_OUT=out/efi-high
python3 tools/modern-pc.py out/efi-high/GTOS-UEFI.raw --profile compact --display none --test out/verify-high
```

此专项测试把帧缓冲重定向至 6 GiB 处的保留物理页，由 QMP 读取实际像素。
它覆盖高地址传递、PAE 映射、绘制和输入响应。真实显卡的高位 BAR、DP 输出和主板固件仍需真机验证。
