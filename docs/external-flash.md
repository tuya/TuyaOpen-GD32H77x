# GD32H77X 烧录入口与独立资源镜像

在 TuyaOpen 环境中进入应用目录，例如 `apps/tuya.ai/your_desk_buddy`。
需要已选择板子的项目配置。以下资源操作不读取 MCU 的 BIN、QIO 或 ELF，
也无需预烧录 `os_fs`。普通 `tos.py flash` 仍走原有 MCU 固件流程。

## 选择烧录设备

Desk Buddy 的平台配置启用 `CONFIG_ENABLE_GD32H77X_FLASH_BACKEND_AUTO=y`。
其他板子的 SWD、DFU、UART 默认选项继续有效。`-p` 可临时指定后端。

| 命令 | 选择方式 |
| --- | --- |
| `tos.py flash` | 按平台配置，自动模式枚举 SWD 和 USB DFU |
| `tos.py flash -p swd` | 只使用 SWD |
| `tos.py flash -p dfu` | 只使用 DFU |
| `tos.py flash -p swd:1` | 当前 SWD 列表中的第 1 个调试器 |
| `tos.py flash -p dfu:2` | 当前 DFU 列表中的第 2 个设备 |
| `tos.py flash -p uart:/dev/ttyUSB0` | 显式使用指定 UART，固件和设备必须支持 ROM ISP |

自动模式发现一个可用入口时直接使用。同一板子的 SWD 和 DFU 分别列出。多个入口时，
交互终端显示统一编号，同时列出各后端从 1 开始的 `-p` 参数。非交互环境报错退出。
设备增减可能改变编号，产线建议用完整 SWD ID、DFU USB 路径或序列号。
自动模式不扫描日志串口。选定设备后，烧录失败不会切换到其他设备重试。

## 打包和单独写入片外 SPI NOR

主机需要 Python 3、CMake、Ninja、C/C++17 编译器。SWD 还需要平台 Arm GNU 工具链和
`requirements-swd.txt` 中的依赖。保持供电，关闭其他调试会话。

```sh
tools=../../../platform/GD32H77X/gd32h77x_os/tools
python "$tools/firmware/pack_assets.py" --input assets --output firmware/your_desk_buddy_assets.bin
tos.py flash --external firmware/your_desk_buddy_assets.bin
```

打包脚本保留目录结构，重新挂载并逐文件核对后替换输出文件。当前三款器件共用
32 MiB 容量、4 KiB 擦除块和 256 B 页。产物为从偏移 0 开始的原始 LittleFS 镜像，
可独立交付给离线烧录器。应用构建不会自动打包素材，也不会将该文件附加到 QIO。

`--external` 必须显式传入镜像路径。当前独立 RAM Loader 适配 GD32H77EIW，
时钟、电源和 SRAM 布局按平台启动配置处理。引脚、SPI 控制器、时钟上限及型号选择
来自[平台 SPI NOR 配置](spi-nor.md)。在应用目录运行时还读取应用的板级覆盖文件。
启用平台 LittleFS 时，烧录前在主机校验大小、挂载并遍历块链。
仅允许 SWD，可加 `-p swd:1`。不接受 `--baud` 或 `--no-verify`。

**该命令会将整个外置卷同步为指定镜像，设备上独有的数据会被覆盖。** 开始前可备份。
工具会暂时复位 MCU 并从 SRAM 执行，检查 JEDEC ID，按 16 KiB 分块计算 SHA-256，
跳过相同块，使用双缓冲传输，在每个块内仅擦写有差异的扇区，最后处理超级块。
若全部匹配则直接结束。写入后重新校验整片，正常退出后复位运行原 MCU 固件。
中途断开可能留下不完整的卷，可用同一镜像再次执行同步。
Sipeed RV CMSIS-DAP 请求 20 MHz，其他探针默认 4 MHz。

## 可选备份和旧 WUI1 迁移

在同一应用目录运行。备份路径必须尚不存在。可加 `--reference 已有镜像` 复用摘要相同的块。

```sh
python "$tools/download/spi_nor_swd.py" backup.bin
```

仅当原备份为旧 WUI1 格式时，以下命令才适用。先转换并核对原备份，再执行受保护的写入。
恢复时需确认当前介质仍与转换后的镜像匹配。

```sh
python "$tools/firmware/import_wui1.py" backup.bin converted
python "$tools/download/spi_nor_swd.py" backup.bin --write converted
# 需要恢复原 WUI1 时单独运行
python "$tools/download/spi_nor_swd.py" backup.bin --restore converted
```

## 旧版依赖 os_fs 的工具实测（仅供对照）


2026-12-23 在 GD32H77EI_DESK_BUDDY 的 GD25Q256E 上完成两次 LittleFS 镜像切换。
使用 Sipeed RV CMSIS-DAP，请求 SWD 20 MHz，开启双缓冲。下表单位为秒。

| 素材切换方向 | 写前核对 | 写入并比对 | 全片回读校验 | 工具总耗时 |
| --- | ---: | ---: | ---: | ---: |
| 干净版 → 原版 | 9.30 | 225.84 | 9.31 | 246.31 |
| 原版 → 干净版 | 9.28 | 226.61 | 9.53 | 247.30 |

每轮写前和写后都核对全部 32 MiB，仅更新 1368 个有差异的 16 KiB 块（21.375 MiB）。
两轮均通过分块 SHA-256 校验及 os_fs 挂载、列目录和卸载测试。总耗时包括 RAM 服务加载、
复位和挂载检查，不含切换 MCU 固件。两轮累计 493.61 秒。

此前使用 DAPLink CMSIS-DAP v1、4 MHz 双缓冲和旧版 RAM 服务，从原版更新至干净版
耗时 635.48 秒（写前 53.07 秒、写入并比对 528.73 秒、回读 51.26 秒）。
同方向总耗时缩短 61.1%。探针和 RAM 服务均有变化，实际耗时还受变更块数量及擦除情况影响。
