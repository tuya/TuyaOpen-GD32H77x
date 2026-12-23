# LittleFS 离线镜像工具

在 TuyaOpen 根目录运行。需要 CMake 3.20、C 和 C++17 编译器。输入目录为普通文件及子目录，输出路径须在输入目录外且尚不存在。

```sh
cmake -S platform/GD32H77X/gd32h77x_os/tools/firmware/littlefs_image -B /tmp/db-lfs-tool
cmake --build /tmp/db-lfs-tool
python3 platform/GD32H77X/gd32h77x_os/tools/firmware/littlefs_image/test_image.py /tmp/db-lfs-tool/littlefs_image
/tmp/db-lfs-tool/littlefs_image pack assets /tmp/assets.lfs 33554432
/tmp/db-lfs-tool/littlefs_image verify assets /tmp/assets.lfs
```

容量以字节为单位，默认 32 MiB，必须与设备配置的卷大小相同。工具使用平台的 LittleFS 源码，块大小为 4096 字节，写入及缓存单元为 256 字节。打包会在主机内存中格式化空白镜像，将内容写入后重新挂载，并逐文件检查。verify 会从磁盘重新读取镜像，对比目录和文件内容。两条命令都不会连接实物设备。

原有 WUI1 资源包和 LittleFS 使用不同的目录格式。保留原资源包，先将其中的文件提取到输入目录。写入整盘镜像会覆盖原有数据，镜像生成和设备烧录是两个独立操作。
