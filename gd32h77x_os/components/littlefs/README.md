# GD32H77X LittleFS

`vendor/` 保存 LittleFS 2.8 的独立源码快照，磁盘格式版本为 2.1。初始文件取自工作区现有的 LittleFS 第三方源码，保留 [BSD-3-Clause 许可证](vendor/LICENSE.md)。平台构建仅使用本目录的源码和配置，不引用 TAL 的头文件、目标或分区。

`gd32_lfs_config.h` 为所有外部符号添加 `gd32_lfs_` 前缀，包括 CRC 函数。升级时用 `nm -g --defined-only` 检查静态库，确保没有导出未加前缀的 `lfs_*` 符号。配置通过库私有编译参数和适配文件的显式包含生效。文件缓存由 TKL 文件句柄分配，卷缓存静态分配。

当前外置 NOR 后端使用整颗已识别设备，从偏移 0 开始。32 MiB 器件使用 8192 个 4096 字节块，最小读单元 4 字节，编程及缓存单元 256 字节，lookahead 128 字节，block_cycles 为 500。挂载失败不会格式化或尝试其他后端。旧 WUI1 镜像需要另行备份和转换。

[平台配置](../../../docs/spi-nor.md)中的 `ENABLE_GD32H77X_EXT_FS` 依赖 `ENABLE_GD32H77X_SPI_NOR`。两者独立于 `ENABLE_FILE_SYSTEM`。后者会影响 SDK 的 KV 后端选择，无需为本组件启用。

从 TuyaOpen 根目录运行以下命令验证真实文件系统实现与模拟介质。

```sh
cmake -S platform/GD32H77X/tests -B /tmp/h77nor-tests -DTOS_PYTHON="$PWD/.venv/bin/python"
cmake --build /tmp/h77nor-tests --target test_spi_nor test_tkl_fs
ctest --test-dir /tmp/h77nor-tests -R 'gd32h77x_(spi_(nor|irq_host)|tkl_fs)' --output-on-failure
```
