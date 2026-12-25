# GD32H77X DMA2D (IPA) 适配

GD32H77X 没有 STM32 风格的 DMA2D，硬件对位模块是 IPA（Image Processing Accelerator）。
TKL 使用公共 `tkl_dma2d` 接口，底层由 `tuyaos_adapter/src/driver/tkl_dma2d.c` 映射到 IPA。

## 能力

| 源格式 | 目标格式 | 操作 |
|---|---|---|
| RGB565 | RGB565 | 硬件二维块拷贝 |
| RGB888 | RGB888 | 硬件二维块拷贝 |
| RGB565 | RGB888 | 格式转换 |
| RGB888 | RGB565 | 格式转换 |
| UYVY422 | RGB565 | YCbCr 格式转换 |
| UYVY422 | RGB888 | YCbCr 格式转换 |
| YUYV422 | RGB565 | YCbCr 格式转换（显式字节序） |
| YUYV422 | RGB888 | YCbCr 格式转换（显式字节序） |

IPA 没有 YUV422 目标格式，因此以 `TUYA_FRAME_FMT_YUV422` 为目标的
`convert` / `memcpy` 返回 `OPRT_NOT_SUPPORTED`，不会回退到 CPU 拷贝。

`TUYA_FRAME_FMT_YUV422` 只表示 packed YUV422，字节序由调用方显式给出：
`tkl_dma2d_convert_yuv422()` 的 `yuv_order` 参数选择 `YUYV422_1P` 或
`UYVY422_1P`；旧接口 `tkl_dma2d_convert()` 保持历史语义，按 UYVY 解释。
平台通过 `TKL_DMA2D_HAS_CONVERT_YUV422` 声明该能力，转换使用 YCbCr
（128 为中心）参数。

## 映射 PSRAM 写入限制

平台在 `boards/GD32H77X/TKL_Kconfig` 声明两个只读的字节对齐要求。
`DMA2D_DST_ADDR_ALIGN` 指实际写入起点，`DMA2D_DST_STRIDE_ALIGN` 指相邻两行
起点的距离。GD32H77X 两项均为 32。启用 DMA2D 时，未声明这些要求的平台
从 `boards/Kconfig` 取得默认值 4 字节。应用可直接使用生成的宏分配缓冲区。
若图像接口按像素表示行距，补齐后的字节数还应为每像素字节数的整数倍。

IPA 的连续写入可能在 PSRAM 的 1 KiB 物理行内回绕。平台在启动 IPA 前检查
映射 PSRAM 的实际目标起点（含坐标偏移），要求按 32 字节对齐。多行写入还要求
目标行距（目标帧宽度乘每像素字节数）为 32 字节的整数倍。单行写入只检查起点。
这项检查不限制片内 SRAM 目标或仅从 PSRAM 读取的操作。

例如 RGB565 有效宽度 248 像素时，可将目标宽度设为 256，源拷贝宽度设为 248。
为每行分配 512 字节，后续读取使用相同行距。即使缓冲区基址对齐，目标裁剪坐标
也可能导致实际起点不对齐。

布局不满足要求时返回 `OPRT_NOT_SUPPORTED`，不会启动 IPA 或产生完成中断。
直接调用 DMA2D 的代码应检查提交结果，仅在提交成功后等待。图像转换和 LVGL
全帧拷贝可在不支持时使用软件路径。超时和传输错误不能作为重写目标的依据。

## 裁剪与 stride

`TKL_DMA2D_FRAME_INFO_T.axis` 指定源/目标块在各自 frame 中的起始像素。
`width_cp` / `height_cp` 为 0 时复制整帧，否则复制指定块，并自动裁剪到源、目标边界。

IPA 的 `FLOFF/BLOFF/DLOFF` 单位是像素，表示当前行复制结束后额外跳过的像素数，
因此驱动配置为：

```text
line_offset = frame.width - copy_width
buffer_addr = frame.pbuf + (axis.y * frame.width + axis.x) * bytes_per_pixel
```

这不是整行 stride，也不是字节偏移。

## 异步完成

`tkl_dma2d_convert()`、`tkl_dma2d_convert_yuv422()` 和 `tkl_dma2d_memcpy()`
配置并启动 IPA 后立即返回。
`IPA_IRQHandler()` 处理以下事件：

- `IPA_INT_FTF`：正常完成，回调 `TUYA_DMA2D_TRANS_COMPLETE_ISR`
- `IPA_INT_TAE` / `IPA_INT_WCF`：访问错误或配置错误，回调
  `TUYA_DMA2D_TRANS_ERROR_ISR`

上层 `tal_dma2d_wait_finish()` 依赖该回调释放传输上下文。

## 配置与验证

```text
CONFIG_ENABLE_DMA2D=y
```

实机自测例程：

```text
examples/peripherals/dma2d/selftest
```

覆盖带 stride/坐标的 RGB565 块拷贝、RGB565 与 RGB888 两个方向的独立转换和
UYVY422→RGB565 转换。
