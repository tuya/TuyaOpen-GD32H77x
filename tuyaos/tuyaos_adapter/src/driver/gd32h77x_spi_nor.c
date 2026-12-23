/* External SPI NOR on a dedicated TKL SPI master. No global address-mode changes. */
#include "gd32h77x_config.h"
#include "gd32h77x_spi_nor.h"
#include "tkl_mutex.h"
#include "tkl_pinmux.h"
#include "gd32h77x_spi_internal.h"
#include "tkl_system.h"
#include "tuya_error_code.h"
#include <string.h>

enum {
    CMD_WAKE = 0xab, CMD_ID = 0x9f, CMD_STATUS = 0x05, CMD_WREN = 0x06, CMD_WRDI = 0x04,
    SR_BUSY = 1, SR_WEL = 2,
    DMA_CHUNK = 4096, VERIFY_CHUNK = 256
};

typedef struct {
    gd32h77x_spi_nor_info_t info;
    uint8_t address_bytes, read, program, erase;
    uint32_t program_ms, erase_ms;
    uint32_t dma_limit_hz; /* Zero keeps the command clock as the upper bound. */
} nor_part_t;

/* These parts share wake, status and write-enable commands. Never infer a
 * geometry or change global address mode from the capacity byte alone. */
static const nor_part_t parts[] = {
#if GD32H77X_SPI_NOR_AUTO_DETECT || GD32H77X_SPI_NOR_GD25Q256E
    {{0xc84019, 32U << 20, 256, 4096}, 4, 0x13, 0x12, 0x21, 50, 2000, 40000000},
#endif
#if GD32H77X_SPI_NOR_AUTO_DETECT || GD32H77X_SPI_NOR_MX25L25645G
    {{0xc22019, 32U << 20, 256, 4096}, 4, 0x13, 0x12, 0x21, 50, 2000, 0},
#endif
#if GD32H77X_SPI_NOR_AUTO_DETECT || GD32H77X_SPI_NOR_PY25Q256HB
    {{0x852019, 32U << 20, 256, 4096}, 4, 0x13, 0x12, 0x21, 50, 2000, 0},
#endif
};
_Static_assert(sizeof(parts) > 0, "Select a supported SPI NOR model");
static const nor_part_t *part;
static gd32h77x_spi_nor_config_t bus;
static TKL_MUTEX_HANDLE mutex;
/* The mutex protects this buffer. File buffers can be unaligned or in DTCM. */
static _Alignas(32) uint8_t dma_block[DMA_CHUNK];
static enum { DMA_UNCHECKED, DMA_READY, DMA_DISABLED } dma_state;

/* Hold software CS across the command and data transfers, including on SPI5. */
static OPERATE_RET transfer(uint8_t opcode, uint32_t addr, const void *tx, void *rx, uint32_t len,
                             uint32_t dma_hz)
{
    uint8_t header[5] = {opcode};
    uint32_t count = 1;
    if (part && (opcode == part->read || opcode == part->program || opcode == part->erase)) {
        for (unsigned i = part->address_bytes; i; --i)
            header[count++] = (uint8_t)(addr >> (8U * (i - 1)));
    }
    OPERATE_RET rc = tkl_gpio_write(bus.cs, TUYA_GPIO_LEVEL_LOW);
    if (rc == OPRT_OK) rc = tkl_spi_send(bus.port, header, count);
    if (rc == OPRT_OK && len) {
        if (dma_hz) rc = gd32h77x_spi_recv_dma(bus.port, rx, len, dma_hz);
        else if (rx) rc = tkl_spi_recv(bus.port, rx, len);
        else rc = tkl_spi_send(bus.port, (void *)tx, len);
    }
    OPERATE_RET release = tkl_gpio_write(bus.cs, TUYA_GPIO_LEVEL_HIGH);
    return rc == OPRT_OK ? release : rc;
}

static OPERATE_RET command(uint8_t opcode, uint32_t addr, const void *tx, void *rx, uint32_t len)
{
    return transfer(opcode, addr, tx, rx, len, 0);
}

static OPERATE_RET wait_ready(uint32_t timeout_ms)
{
    uint32_t start = tkl_system_get_millisecond();
    for (;;) {
        uint8_t status;
        OPERATE_RET rc = command(CMD_STATUS, 0, NULL, &status, 1);
        if (rc != OPRT_OK) return rc;
        if (!(status & SR_BUSY)) return OPRT_OK;
        if ((uint32_t)(tkl_system_get_millisecond() - start) >= timeout_ms) return OPRT_TIMEOUT;
        tkl_system_sleep(1);
    }
}

OPERATE_RET gd32h77x_spi_nor_get_info(gd32h77x_spi_nor_info_t *info)
{
    if (!info) return OPRT_INVALID_PARM;
    if (!part) return OPRT_COM_ERROR;
    *info = part->info;
    return OPRT_OK;
}

OPERATE_RET gd32h77x_spi_nor_init(const gd32h77x_spi_nor_config_t *cfg, gd32h77x_spi_nor_info_t *info)
{
    if (!cfg || !info || (unsigned)cfg->port >= TUYA_SPI_NUM_MAX || !cfg->hz ||
        (unsigned)cfg->cs >= TUYA_GPIO_NUM_MAX || cfg->cs == cfg->clk || cfg->cs == cfg->mosi ||
        cfg->cs == cfg->miso || cfg->clk == cfg->mosi || cfg->clk == cfg->miso || cfg->miso == cfg->mosi) {
        return OPRT_INVALID_PARM;
    }
    if (part) {
        if (cfg->port != bus.port || cfg->cs != bus.cs || cfg->clk != bus.clk ||
            cfg->miso != bus.miso || cfg->mosi != bus.mosi || cfg->hz != bus.hz ||
            cfg->dma_read_hz != bus.dma_read_hz) return OPRT_INVALID_PARM;
        return gd32h77x_spi_nor_get_info(info);
    }

    *info = (gd32h77x_spi_nor_info_t){0};
    bus = *cfg;
    const TUYA_GPIO_BASE_CFG_T cs = {
        .mode = TUYA_GPIO_PUSH_PULL, .direct = TUYA_GPIO_OUTPUT, .level = TUYA_GPIO_LEVEL_HIGH,
    };
    const TUYA_SPI_BASE_CFG_T spi = {
        .role = TUYA_SPI_ROLE_MASTER, .type = TUYA_SPI_SOFT_TYPE, .mode = TUYA_SPI_MODE0,
        .databits = TUYA_SPI_DATA_BIT8, .bitorder = TUYA_SPI_ORDER_MSB2LSB, .freq_hz = cfg->hz,
    };
    OPERATE_RET rc = tkl_gpio_init(bus.cs, &cs);
    if (rc != OPRT_OK) return rc;
    const TUYA_PIN_FUNC_E base = TUYA_SPI0_MISO + 4U * bus.port;
    rc = tkl_io_pinmux_config(bus.miso, base);
    if (rc == OPRT_OK) rc = tkl_io_pinmux_config(bus.mosi, base + 1);
    if (rc == OPRT_OK) rc = tkl_io_pinmux_config(bus.clk, base + 2);
    if (rc == OPRT_OK) rc = tkl_spi_init(bus.port, &spi);
    if (rc != OPRT_OK) {
        tkl_gpio_deinit(bus.cs);
        return rc;
    }

    const nor_part_t *selected = NULL;
    uint8_t id[3];
    rc = command(CMD_WAKE, 0, NULL, NULL, 0);
    if (rc == OPRT_OK) {
        tkl_system_sleep(2);
        rc = command(CMD_ID, 0, NULL, id, sizeof(id));
    }
    if (rc == OPRT_OK) {
        info->jedec_id = ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
        rc = OPRT_NOT_SUPPORTED;
        for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
            if (parts[i].info.jedec_id != info->jedec_id) continue;
            rc = wait_ready(parts[i].erase_ms);
            if (rc == OPRT_OK) selected = &parts[i];
            break;
        }
    }
    if (rc == OPRT_OK) rc = tkl_mutex_create_init(&mutex);
    if (rc != OPRT_OK) {
        tkl_spi_deinit(bus.port);
        tkl_gpio_deinit(bus.cs);
        return rc;
    }
    part = selected;
    return gd32h77x_spi_nor_get_info(info);
}

static OPERATE_RET begin(uint32_t offset, uint32_t len)
{
    if (!part) return OPRT_COM_ERROR;
    if (!len || offset >= part->info.size || len > part->info.size - offset) return OPRT_INVALID_PARM;
    OPERATE_RET rc = tkl_mutex_lock(mutex);
    if (rc != OPRT_OK) return rc;
    rc = wait_ready(part->erase_ms);
    if (rc != OPRT_OK) tkl_mutex_unlock(mutex);
    return rc;
}

OPERATE_RET gd32h77x_spi_nor_read(uint32_t offset, void *data, uint32_t len)
{
    if (!data) return OPRT_INVALID_PARM;
    OPERATE_RET rc = begin(offset, len);
    if (rc != OPRT_OK) return rc;
    uint8_t *dst = data;
    while (bus.dma_read_hz && dma_state != DMA_DISABLED && len >= part->info.page_size) {
        uint32_t n = len < DMA_CHUNK ? len : DMA_CHUNK;
        /* Validate the first actual transfer against a separate polling read. */
        if (dma_state == DMA_UNCHECKED) {
            rc = command(part->read, offset, NULL, dst, n);
            if (rc != OPRT_OK) break;
        }
        uint32_t limit = part->dma_limit_hz ? part->dma_limit_hz : bus.hz;
        uint32_t hz = bus.dma_read_hz < limit ? bus.dma_read_hz : limit;
        rc = transfer(part->read, offset, NULL, dma_block, n, hz);
        if (rc != OPRT_OK || (dma_state == DMA_UNCHECKED && memcmp(dst, dma_block, n))) {
            dma_state = DMA_DISABLED;
            /* Reissue the opcode and address under a fresh chip select. */
            rc = OPRT_OK;
            break;
        }
        dma_state = DMA_READY;
        memcpy(dst, dma_block, n);
        dst += n;
        offset += n;
        len -= n;
    }
    if (rc == OPRT_OK && len) rc = command(part->read, offset, NULL, dst, len);
    tkl_mutex_unlock(mutex);
    return rc;
}

static OPERATE_RET modify(uint32_t offset, const uint8_t *data, uint32_t len)
{
    OPERATE_RET rc = begin(offset, len);
    if (rc != OPRT_OK) return rc;
    while (len) {
        uint32_t chunk = data ? part->info.page_size - offset % part->info.page_size : part->info.erase_size;
        if (chunk > len) chunk = len;
        uint8_t status;
        rc = command(CMD_WREN, 0, NULL, NULL, 0);
        if (rc == OPRT_OK) rc = command(CMD_STATUS, 0, NULL, &status, 1);
        if (rc == OPRT_OK && (status & (SR_WEL | SR_BUSY)) != SR_WEL) rc = OPRT_COM_ERROR;
        if (rc == OPRT_OK) {
            rc = command(data ? part->program : part->erase, offset, data, NULL, data ? chunk : 0);
        }
        if (rc == OPRT_OK) rc = wait_ready(data ? part->program_ms : part->erase_ms);
        if (rc != OPRT_OK) {
            (void)command(CMD_WRDI, 0, NULL, NULL, 0);
            break;
        }
        /* Protected blocks can silently ignore an otherwise valid command. */
        uint8_t check[VERIFY_CHUNK];
        for (uint32_t i = 0; i < chunk; i += VERIFY_CHUNK) {
            uint32_t n = chunk - i > VERIFY_CHUNK ? VERIFY_CHUNK : chunk - i;
            rc = command(part->read, offset + i, NULL, check, n);
            if (rc != OPRT_OK) break;
            for (uint32_t j = 0; j < n; ++j) {
                if (check[j] != (data ? data[i + j] : 0xff)) {
                    rc = OPRT_COM_ERROR;
                    break;
                }
            }
            if (rc != OPRT_OK) break;
        }
        if (rc != OPRT_OK) break;
        if (data) data += chunk;
        offset += chunk;
        len -= chunk;
    }
    tkl_mutex_unlock(mutex);
    return rc;
}

OPERATE_RET gd32h77x_spi_nor_program(uint32_t offset, const void *data, uint32_t len)
{
    if (!data) return OPRT_INVALID_PARM;
    return modify(offset, data, len);
}

OPERATE_RET gd32h77x_spi_nor_erase(uint32_t offset, uint32_t len)
{
    if (!part) return OPRT_COM_ERROR;
    if (offset % part->info.erase_size || len % part->info.erase_size) return OPRT_INVALID_PARM;
    return modify(offset, NULL, len);
}
