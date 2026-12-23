#pragma once
#include "tkl_spi.h"

/* Task context, dedicated 8-bit master with software CS. The caller owns
 * whole 32-byte cache lines, including any padding after the last byte. */
OPERATE_RET gd32h77x_spi_recv_dma(TUYA_SPI_NUM_E port, void *buf, uint32_t len, uint32_t hz);
