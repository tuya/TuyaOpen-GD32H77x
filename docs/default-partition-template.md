# GD32H77X 默认分区模板

## 适用范围

本文描述平台自维护的芯片默认分区：

```text
platform/GD32H77X/gd32h77x_os/chips/<canonical-chip>/partitions.csv
```

构建存在板级 `boards/GD32H77X/<board>/platform_config/partitions.csv` 时，板级文件会
整份覆盖芯片默认布局，不与默认布局按字段合并。板级 override 也必须满足本文的 A/B
槽约束，但可以按实际板载介质调整地址和容量。`GD32H77EI_DESK_BUDDY` 已删除原板级
override，直接使用 `GD32H77EIW` 的芯片默认布局。

父分区统一命名为 `tuya`，resolver 根据名称映射为 `kv` role；`tuya_*` 是它的子区。
CSV 中不再单独保留名为 `kv` 的父行。

## 统一设计目标

所有可执行 ECNVM 的双槽型号采用以下顺序：

```text
boot
primary(A CNVM)
staging(B CNVM)
scratch
metadata
cnvm_reserved
ecnvm_code(A ECNVM)
ecnvm_staging(B ECNVM)
tuya parent + Tuya KV subareas
```

固定约束：

- boot 固定从 `0x08000000` 开始，大小 64 KiB。
- `primary` 必须紧跟 boot，并作为应用启动向量区。
- `primary` 和 `staging` 必须等大。
- `scratch` 固定 64 KiB，供单 UG 补丁表临时落盘。
- `metadata` 固定 128 KiB，由两个 64 KiB 记录扇区交替提交。
- `ecnvm_code` 和 `ecnvm_staging` 必须等大、紧邻，并结束在 KV 分区之前。
- 片内 ECNVM 型号在尾部固定保留 512 KiB Tuya KV；父分区名为 `tuya`，role 为
  `kv`，`tuya_*` 是其内部子区。
- OTA 只写非运行槽和 scratch，不写 boot、metadata、KV 或 `cnvm_reserved`。

## 模板一：1.625 MiB CNVM，无 ECNVM

适用于：

```text
GD32H779II  GD32H779VI  GD32H779ZI
GD32H77DII  GD32H77EII
```

| 分区 | CNVM 偏移 | 大小 | CPU/logical 地址 |
| --- | ---: | ---: | --- |
| `boot` | 0 KiB | 64 KiB | `0x08000000` |
| `primary` | 64 KiB | 512 KiB | `0x08010000` |
| `staging` | 576 KiB | 512 KiB | `0x08090000` |
| `scratch` | 1088 KiB | 64 KiB | `0x08110000` |
| `metadata` | 1152 KiB | 128 KiB | `0x08120000` |
| `tuya` | 1280 KiB | 384 KiB | `0x08140000` |

计算：

```text
CNVM slot = (1664 KiB - 64 boot - 64 scratch - 128 metadata - 384 tuya) / 2
          = 512 KiB
```

这些 DFP target 没有片内 ECNVM，因此不能构建当前“CNVM + ECNVM 双介质”单 UG
乒乓 OTA。resolver 会把 OTA policy 标记为 `planned_not_implemented`。不能为了形式
统一而声明不存在的 `ecnvm_code/ecnvm_staging`。

CNVM 擦除粒度为 64 KiB，因此这 384 KiB 父分区的六个 Tuya 子区都按 64 KiB 划分：

| 子区 | 相对 `tuya` 起点 | 大小 |
| --- | ---: | ---: |
| `tuya_uf` | 0 KiB | 64 KiB |
| `tuya_kv_data` | 64 KiB | 64 KiB |
| `tuya_kv_key` | 128 KiB | 64 KiB |
| `tuya_kv_swap` | 192 KiB | 64 KiB |
| `tuya_user0` | 256 KiB | 64 KiB |
| `tuya_kv_protect` | 320 KiB | 64 KiB |

不能在该介质上使用 ECNVM 的 256/64/4/16/128/8 KiB 子区尺寸，因为小于 64 KiB
的擦除范围无法满足 CNVM sector 几何。

## 模板二：2 MiB CNVM + 3.5 MiB ECNVM

适用于：

```text
GD32H779IP  GD32H779VP  GD32H779ZP
GD32H77DIP  GD32H77EIP  GD32H77RAP
```

### CNVM

| 分区 | CNVM 偏移 | 大小 | CPU/logical 地址 |
| --- | ---: | ---: | --- |
| `boot` | 0 KiB | 64 KiB | `0x08000000` |
| `primary` | 64 KiB | 832 KiB | `0x08010000` |
| `staging` | 896 KiB | 832 KiB | `0x080E0000` |
| `scratch` | 1728 KiB | 64 KiB | `0x081B0000` |
| `metadata` | 1792 KiB | 128 KiB | `0x081C0000` |
| `cnvm_reserved` | 1920 KiB | 128 KiB | `0x081E0000` |

### ECNVM

| 分区 | ECNVM 偏移 | 大小 | CPU/logical 地址 |
| --- | ---: | ---: | --- |
| `ecnvm_code` | 0 KiB | 1536 KiB | `0x08200000` |
| `ecnvm_staging` | 1536 KiB | 1536 KiB | `0x08380000` |
| `tuya` | 3072 KiB | 512 KiB | `0x08500000` |

ECNVM 双槽计算：

```text
code/staging = (3584 KiB - 512 KiB tuya) / 2
             = 1536 KiB
```

## 模板三：2 MiB CNVM + 7.5 MiB ECNVM

适用于：

```text
GD32H779IW  GD32H779VW  GD32H779ZW
GD32H77DIW  GD32H77EIW
```

CNVM 与模板二完全相同：

```text
boot 64 KiB + primary 832 KiB + staging 832 KiB +
scratch 64 KiB + metadata 128 KiB + cnvm_reserved 128 KiB
```

ECNVM：

| 分区 | ECNVM 偏移 | 大小 | CPU/logical 地址 |
| --- | ---: | ---: | --- |
| `ecnvm_code` | 0 KiB | 3584 KiB | `0x08200000` |
| `ecnvm_staging` | 3584 KiB | 3584 KiB | `0x08580000` |
| `tuya` | 7168 KiB | 512 KiB | `0x08900000` |

计算：

```text
code/staging = (7680 KiB - 512 KiB tuya) / 2
             = 3584 KiB
```

## Tuya KV 子区

ECNVM 尾部 512 KiB `tuya` 父分区内部保持统一子区：

| 子区 | 相对 KV 起点 | 大小 |
| --- | ---: | ---: |
| `tuya_uf` | 0 KiB | 256 KiB |
| `tuya_kv_data` | 256 KiB | 64 KiB |
| `tuya_kv_key` | 320 KiB | 4 KiB |
| `tuya_kv_swap` | 324 KiB | 16 KiB |
| `tuya_user0` | 340 KiB | 128 KiB |
| `tuya_kv_protect` | 468 KiB | 8 KiB |

KV 父分区结束地址必须等于对应 ECNVM 设备的映射边界。子区与父分区重叠是 resolver
允许的父子关系，不应作为普通分区重叠处理。

## 通用计算公式

有片内 ECNVM 时：

```text
cnvm_slot = (CNVM_capacity - boot - scratch - metadata - cnvm_reserved) / 2
ecnvm_slot = (ECNVM_capacity - tuya) / 2
```

无片内 ECNVM 时：

```text
cnvm_slot = (CNVM_capacity - boot - scratch - metadata - tuya) / 2
```

所有结果必须满足对应设备的擦除粒度并要求 64 KiB 对齐。当前支持容量得到的结果
只有 640 KiB、832 KiB、1536 KiB 和 3584 KiB；新增器件不能直接套用字符串，必须
从 `geometries.json` 的真实容量计算并运行 resolver 校验。

## 与单 UG 差分工具的关系

`ota_union_image.py` 不要求 CNVM 和 ECNVM 两者等长。它们本来就是不同容量：

- 工具分别使用槽镜像头里的 CNVM/ECNVM offset、size 和 CRC。
- CNVM/ECNVM 的 A→B 地址 delta 由 resolved layout 自动计算。
- 差分工具只要求 A/B 链接镜像总长度一致，并要求同一分区在 A/B 中尺寸一致。
- 补丁表必须能够放入 64 KiB scratch；超过时构建 fail closed。

因此 3.5 MiB ECNVM 和 7.5 MiB ECNVM 使用同一 UG/patch 格式，不需要维护两套差分
工具。只有当 A/B 同名分区尺寸不一致、镜像总长度不一致、补丁格式或槽地址语义变化
时，才需要升级工具和运行时。

## 检查命令

```bash
python3 platform/GD32H77X/tests/test_format_layout_csv.py
python3 platform/GD32H77X/tests/test_memory_layout.py
```

`test_memory_layout.py` 会对全部 16 个 canonical target 验证：

- CNVM 分区总和等于芯片 CNVM 容量；
- primary/staging 等大；
- scratch 为 64 KiB、metadata 为 128 KiB；
- 有 ECNVM 的型号具有等大的 code/staging 和 512 KiB `tuya` 父分区；
- 无 ECNVM 的型号具有 384 KiB `tuya` 父分区和六个 64 KiB 子区，且不会伪造
  ECNVM 分区；
- 有完整双槽 ECNVM 的型号 OTA policy 为 `implemented`。
