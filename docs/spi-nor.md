# GD32H77X 外置 SPI NOR

[驱动接口](../tuyaos/tuyaos_adapter/include/spi/gd32h77x_spi_nor.h) 供平台文件系统后端和板级诊断使用。驱动使用 TKL SPI、GPIO、pinmux、互斥锁和系统时钟，不依赖 TAL，也不注册内部 Flash 分区。启用它无需修改 `ENABLE_FILE_SYSTEM` 或 KV 配置。

## 新板接入

平台选项定义在 `platform/GD32H77X/Kconfig`。在板子的 `platform_config/gd32h77x.config`
填写硬件连接。应用可用 `platform_config/<板名>.config` 覆盖。以下为 GD32H77EI_DESK_BUDDY 的配置。

```ini
CONFIG_ENABLE_GD32H77X_SPI_NOR=y
CONFIG_GD32H77X_SPI_NOR_AUTO_DETECT=y
CONFIG_GD32H77X_SPI_NOR_NUMBER=5
CONFIG_GD32H77X_SPI_NOR_SCK="PA5"
CONFIG_GD32H77X_SPI_NOR_MISO="PA6"
CONFIG_GD32H77X_SPI_NOR_MOSI="PA7"
CONFIG_GD32H77X_SPI_NOR_CS="PE11"
CONFIG_GD32H77X_SPI_NOR_CLOCK_HZ=12000000
CONFIG_GD32H77X_SPI_NOR_DMA_READ_CLOCK_HZ=40000000
CONFIG_ENABLE_GD32H77X_EXT_FS=y
```

- 未启用 SPI NOR 时不编译驱动。只需裸读写时关闭 `ENABLE_GD32H77X_EXT_FS`。
  开启后 `DEV_EXT_FLASH` 使用平台自己的 LittleFS。无需改变 SDK 的 `ENABLE_FILE_SYSTEM` 或 KV 分区。
- 自动探测编译所有受支持的器件参数。固定型号时用 `CONFIG_GD32H77X_SPI_NOR_GD25Q256E=y`、
  `CONFIG_GD32H77X_SPI_NOR_MX25L25645G=y` 或 `CONFIG_GD32H77X_SPI_NOR_PY25Q256HB=y`
  替换自动探测选项。固定模式仅保留该型号，仍核验 JEDEC ID。
- 控制器必须独占，片选为低有效 GPIO。生成配置时检查信号路由、引脚重复及与 AT SPI 的总线冲突。
  还需自行核对板上其他未纳入平台配置的外设。时钟值为上限，DMA 时钟设为 0 时使用轮询。
- TuyaOpen 平台入口在调度器运行后、应用启动前自动初始化。板级无需重复调用。
  使用自定义入口的独立工程需在任务中串行初始化。生成结果见构建目录下
  `gd32h77x/generated/platform_config/`。

驱动管理一颗常驻设备。重复传入同一配置返回已识别的信息。探测只发送唤醒、读 ID 和读状态命令。未知 ID 返回 `OPRT_NOT_SUPPORTED`，保留读到的 ID，禁止后续数据操作。平台启动日志中的 `SPI NOR JEDEC` 可用于确认实装器件。

## 支持范围和数据操作

当前识别表来自 DeskBuddy 参考工程，包含 MX25L25645G (`c22019`)、PY25Q256HB (`852019`)、GD25Q256E (`c84019`)。三种配置均按 32 MiB、256 字节页和 4 KiB 扇区处理。新增料号先确认地址宽度、读写擦除指令、状态位、几何参数和超时，不能仅凭容量字节放行。各料号仍需在对应实物上验证。

- `gd32h77x_spi_nor_get_info` 返回容量和粒度，单位为字节。所有地址都是从芯片起点计的字节偏移，长度必须大于零。
- 读、编程、擦除使用独立四字节地址指令 `13h`、`12h`、`21h`。驱动不会切换全局地址模式。
- 编程按页拆分，调用方负责预擦除。擦除起点和长度均须按扇区对齐。两种操作都会等待完成并回读校验。失败时可能已有部分数据改变。
- 单次操作内部串行化。上层自行管理分区边界和跨调用事务。现有资源盘只能做只读检查，写擦测试使用明确划出的空闲扇区或测试芯片。

## 可选的 DMA 顺序读

`dma_read_hz` 为零时仅轮询。Desk Buddy 在板级配置中启用 DMA，探测、命令、写入、擦除和写后校验保持原频率。只有识别到 GD25Q256E 时才为 DMA 数据阶段使用新的频率上限，其他已识别料号仍使用原频率。实际分频取不超过所配置上限的 SPI 时钟。换板时应重新验证时序。

单次读取至少 256 字节时，每次最多传输 4096 字节。首笔先用轮询取一份参考数据，随后与 DMA 结果比对。比对失败或 DMA 返回错误时会重新发送当前地址并以轮询重读，本次启动剩余读取也使用轮询。正常的 DMA 传输等待收发两个中断，再检查 SPI 结束标志。信号量按端口复用，两个 DMA 通道用后释放。独立的 4 KiB 对齐缓冲可接收非对齐或 DTCM 目标的读取。

LittleFS 以 4 字节为最小读取单位，原有 256 字节编程粒度和磁盘格式不变。对 4 KiB 擦除块，连续两次 256 字节缓存填充后，第二次会连同块内剩余数据一起读取。挂载、编程和擦除时丢弃预读内容。挂载期间须由文件系统独占介质，避免绕过它直接写入。该缓存由整个卷共享，另占 4 KiB。块头 64 字节范围中的 4 字节读取还可命中 64 项地址缓存，占 512 字节，与顺序缓存同步失效。

## 主机回归

在 TuyaOpen 根目录执行以下命令。模拟设备覆盖 16 MiB 边界两侧各一个扇区，验证地址、跨页拆分、擦除、写保护、超时和错误清理。SPI 回归同时检查软件片选模式保留 PA4、硬件片选模式配置 PA4。

```sh
cmake -S platform/GD32H77X/tests -B /tmp/h77nor-tests -DTOS_PYTHON="$PWD/.venv/bin/python"
cmake --build /tmp/h77nor-tests --target test_spi_nor test_spi_nor_fixed test_tkl_fs
ctest --test-dir /tmp/h77nor-tests -R 'gd32h77x_(spi_nor|tkl_fs)' --output-on-failure
```
