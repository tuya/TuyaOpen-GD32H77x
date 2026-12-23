#ifndef GD32H77X_SPI_NOR_H
#define GD32H77X_SPI_NOR_H

#include "tuya_cloud_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    TUYA_SPI_NUM_E port;
    TUYA_GPIO_NUM_E clk, miso, mosi, cs;
    uint32_t hz;
    uint32_t dma_read_hz; /* Zero disables DMA. Only the data phase may use this clock. */
} gd32h77x_spi_nor_config_t;

typedef struct {
    uint32_t jedec_id;
    uint32_t size;
    uint32_t page_size;
    uint32_t erase_size;
} gd32h77x_spi_nor_info_t;

/* One dedicated SPI bus. Call from serialized board startup in task context.
 * The device stays registered for the firmware lifetime. Probe never writes flash. */
OPERATE_RET gd32h77x_spi_nor_init(const gd32h77x_spi_nor_config_t *cfg, gd32h77x_spi_nor_info_t *info);
OPERATE_RET gd32h77x_spi_nor_get_info(gd32h77x_spi_nor_info_t *info);
OPERATE_RET gd32h77x_spi_nor_read(uint32_t offset, void *data, uint32_t len);
/* Program only erased bits. No implicit erase. Failed writes may be partial. */
OPERATE_RET gd32h77x_spi_nor_program(uint32_t offset, const void *data, uint32_t len);
/* Both arguments must be multiples of erase_size. */
OPERATE_RET gd32h77x_spi_nor_erase(uint32_t offset, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif
