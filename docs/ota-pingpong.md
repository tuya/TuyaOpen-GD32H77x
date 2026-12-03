# GD32H77X 单文件内部乒乓 OTA

## 范围

GD32H77X 使用 CNVM + ECNVM 双槽乒乓升级，但云端只接收一个
`<project>_UG_<version>.bin`。应用不感知 A/B 槽，也不提供 OTA 确认回调；升级入口
仍是通用 `tkl_ota_*`。

## 槽位

| 介质 | A 槽 | B 槽 |
| --- | --- | --- |
| CNVM | `primary` `[0x08010000,0x080E0000)` | `staging` `[0x080E0000,0x081B0000)` |
| ECNVM | `ecnvm_code` `[0x08200000,0x08580000)` | `ecnvm_staging` `[0x08580000,0x08900000)` |

`boot` 固定为 `[0x08000000,0x08010000)`，OTA 永不擦除。metadata 位于
`[0x081C0000,0x081E0000)`，两个 64 KiB 扇区交替提交。补丁表 OTA 期间临时写入
`scratch` `[0x081B0000,0x081C0000)`，不增加永久 flash 分区。

## 单 UG 包

`build_firmware.py` 内部仍会链接一次 A 槽镜像和一次 B 槽镜像，但这两个槽镜像只作为
构建中间件，不进入发布目录。发布目录只暴露：

```text
<project>_QIO_<version>.bin   # 本地烧录基线
<project>_UG_<version>.bin    # 云端 OTA
```

UG 结构为：

```text
256 B union header
patch table
padding
A-slot slot image
```

补丁表按 32 位字偏移排序，逐条保存可变长度偏移差、类型和可选显式值。地址重定位通常
只需 `+0x380000`（ECNVM）或 `+0x0D0000`（CNVM），因此当前应用约 34 KiB 的表已能覆盖
完整 2 MiB OTA 包。构建工具会实际应用补丁，并强制断言：

```text
A slot image + patch == B slot image
```

补丁表超过 scratch 容量时构建直接失败，不会生成不可升级的 UG。

## 升级流程

### 当前运行 A

1. UG 头先写到 RAM，校验头 CRC、layout id、包长和补丁范围。
2. 补丁表按下载顺序写入 scratch，校验下载 CRC 和 flash 回读 CRC。
3. 擦除 B 槽，接收 UG 内的 A 基础镜像。
4. 按补丁表流式生成 B 镜像并写入 B 槽，不把整张补丁表加载到 RAM。
5. 最后一包完成 CNVM、ECNVM、A 基础镜像和补丁后目标镜像 CRC 校验。
6. 全部通过后才提交 metadata；随后 `tkl_ota_end_notify(TRUE)` 自动重启。

### 当前运行 B

同一个 UG 中的 A 基础镜像就是目标镜像。流程跳过补丁应用，直接校验并写回 A 槽，
再提交 metadata 并重启，因此云端不需要区分 A 包和 B 包。

## 内存与提速

- OTA 开始动态申请 64 KiB 写聚合缓冲；失败时自动退守 4 KiB。
- 该缓冲只在 OTA 期间占用，结束、失败或下一次 start 时释放。
- 网络/TLS 层不感知补丁格式，仍走通用 `tkl_ota_data_process()`。

## 掉电行为

- 补丁写入 scratch 时旧槽不动。
- 擦除或写入目标槽时，当前运行槽保持完整。
- 任意 CRC 失败都不会提交 metadata。
- metadata 使用两个扇区交替写入，半写或 CRC 损坏时 bootloader 使用上一条有效记录。
- 目标槽向量非法时 bootloader 回退当前有效槽。
- 不要求下载续传；失败后重新下发完整 UG 即可再次升级。

## 当前边界

该实现不保存第三个备份槽，不在新版本运行后做业务健康确认，也不支持断点续传。
GD32H77X 没有用户代码地址重映射能力，因此单包便携性由构建期差分补丁实现，而不是
运行期 bank swap。
