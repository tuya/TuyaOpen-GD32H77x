/* Exercise the production adapter against a small window spanning 16 MiB. */
#include <assert.h>
#include <string.h>
#include "gd32h77x_spi_nor.h"
#include "tkl_mutex.h"
#include "tkl_pinmux.h"
#include "../tuyaos/tuyaos_adapter/src/driver/gd32h77x_spi_internal.h"
#include "tkl_system.h"
#include "tuya_error_code.h"

#define BASE (0x1000000U - 4096U)
static uint8_t flash[8192], id[] = {0xff, 0xff, 0xff};
static uint8_t opcode, status;
static uint32_t addr, now, programs, erases, selects;
static int selected, locked, fail_rx, block_wren, protect;

SYS_TIME_T tkl_system_get_millisecond(void) { return now; }
void tkl_system_sleep(uint32_t ms) { now += ms; }
OPERATE_RET tkl_mutex_create_init(TKL_MUTEX_HANDLE *m) { *m = &locked; return OPRT_OK; }
OPERATE_RET tkl_mutex_lock(TKL_MUTEX_HANDLE m)
{
    assert(m == &locked && !locked);
    locked = 1;
    return OPRT_OK;
}
OPERATE_RET tkl_mutex_unlock(TKL_MUTEX_HANDLE m)
{
    assert(m == &locked && locked && !selected);
    locked = 0;
    return OPRT_OK;
}
OPERATE_RET tkl_gpio_init(TUYA_GPIO_NUM_E pin, const TUYA_GPIO_BASE_CFG_T *cfg)
{
    assert(pin == 75 && cfg->level == TUYA_GPIO_LEVEL_HIGH);
    return OPRT_OK;
}
OPERATE_RET tkl_gpio_deinit(TUYA_GPIO_NUM_E pin) { assert(pin == 75); return OPRT_OK; }
OPERATE_RET tkl_gpio_write(TUYA_GPIO_NUM_E pin, TUYA_GPIO_LEVEL_E level)
{
    assert(pin == 75 && selected == (level == TUYA_GPIO_LEVEL_HIGH));
    selected = !selected;
    if (selected) {
        ++selects;
        opcode = 0;
    }
    return OPRT_OK;
}
OPERATE_RET tkl_io_pinmux_config(TUYA_PIN_NAME_E pin, TUYA_PIN_FUNC_E func)
{
    assert((pin == 5 && func == TUYA_SPI5_CLK) || (pin == 6 && func == TUYA_SPI5_MISO) ||
           (pin == 7 && func == TUYA_SPI5_MOSI));
    return OPRT_OK;
}
OPERATE_RET tkl_spi_init(TUYA_SPI_NUM_E port, const TUYA_SPI_BASE_CFG_T *cfg)
{
    assert(port == 5 && cfg->type == TUYA_SPI_SOFT_TYPE && cfg->freq_hz == 12000000);
    return OPRT_OK;
}
OPERATE_RET tkl_spi_deinit(TUYA_SPI_NUM_E port) { assert(port == 5); return OPRT_OK; }
OPERATE_RET tkl_spi_send(TUYA_SPI_NUM_E port, void *buf, uint32_t n)
{
    uint8_t *p = buf;
    assert(port == 5 && selected && n);
    if (opcode) {
        assert(opcode == 0x12 && locked && status == 2 && addr % 256 + n <= 256);
        assert(addr >= BASE && addr + n <= BASE + sizeof(flash));
        ++programs;
        if (!protect) {
            for (uint32_t i = 0; i < n; ++i) flash[addr - BASE + i] &= p[i];
        }
        status = 0;
        return OPRT_OK;
    }
    opcode = *p;
    if (opcode == 0x13 || opcode == 0x12 || opcode == 0x21) {
        assert(n == 5 && locked);
        addr = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 8) | p[4];
        if (opcode == 0x21) {
            assert(status == 2 && (addr == BASE || addr == BASE + 4096));
            memset(flash + (addr - BASE), 0xff, 4096);
            status = 0;
            ++erases;
        }
    } else {
        assert(n == 1);
        switch (opcode) {
        case 0xab: case 0x9f: case 5: break;
        case 6: assert(locked); status = block_wren ? 0 : 2; break;
        case 4: assert(locked); status = 0; break;
        default: assert(0);
        }
    }
    return OPRT_OK;
}
OPERATE_RET tkl_spi_recv(TUYA_SPI_NUM_E port, void *buf, uint32_t n)
{
    assert(port == 5 && selected);
    if (opcode == 5) {
        assert(n == 1);
        *(uint8_t *)buf = status;
    } else if (opcode == 0x9f) {
        assert(n == 3);
        memcpy(buf, id, n);
    } else {
        assert(opcode == 0x13 && addr >= BASE && addr + n <= BASE + sizeof(flash));
        if (fail_rx) return OPRT_COM_ERROR;
        memcpy(buf, flash + (addr - BASE), n);
    }
    return OPRT_OK;
}
static int dma_calls, dma_fail, dma_corrupt;

OPERATE_RET gd32h77x_spi_recv_dma(TUYA_SPI_NUM_E port, void *buf, uint32_t n, uint32_t hz)
{
    assert(hz == (id[0] == 0xc8 ? 40000000U : 12000000U));
    assert(((uintptr_t)buf & 31U) == 0 && n >= 256 && n <= 4096);
    ++dma_calls;
    if (dma_fail) return OPRT_TIMEOUT;
    OPERATE_RET rc = tkl_spi_recv(port, buf, n);
    if (dma_corrupt) ((uint8_t *)buf)[n - 1] ^= 1;
    return rc;
}

int main(int argc, char **argv)
{
    gd32h77x_spi_nor_config_t cfg = {5, 5, 6, 7, 75, 12000000, 40000000};
    gd32h77x_spi_nor_info_t info;
    uint8_t input[530], output[530];
    memset(input, 0x5a, sizeof(input));
    assert(gd32h77x_spi_nor_init(&cfg, &info) == OPRT_NOT_SUPPORTED);
    assert(info.jedec_id == 0xffffff && !info.size);
    assert(gd32h77x_spi_nor_erase(BASE, 4096) != OPRT_OK);
    id[0] = 0xc8; id[1] = 0x40; id[2] = 0x19;
#if GD32H77X_SPI_NOR_MX25L25645G
    assert(gd32h77x_spi_nor_init(&cfg, &info) == OPRT_NOT_SUPPORTED);
    assert(info.jedec_id == 0xc84019 && !info.size);
    assert(gd32h77x_spi_nor_program(BASE, input, 1) != OPRT_OK && !programs);
    id[0] = 0xc2; id[1] = 0x20;
#else
    if (argc > 1 && !strcmp(argv[1], "py")) {
        id[0] = 0x85; id[1] = 0x20;
    }
#endif
    assert(gd32h77x_spi_nor_init(&cfg, &info) == OPRT_OK);
    assert(info.size == 0x2000000 && info.page_size == 256 && info.erase_size == 4096);
    uint32_t count = selects;
    assert(gd32h77x_spi_nor_init(&cfg, &info) == OPRT_OK);
    assert(gd32h77x_spi_nor_read(info.size - 1, input, 2) == OPRT_INVALID_PARM);
    assert(gd32h77x_spi_nor_program(2, input, UINT32_MAX) == OPRT_INVALID_PARM);
    assert(gd32h77x_spi_nor_erase(1, 4096) == OPRT_INVALID_PARM);
    assert(gd32h77x_spi_nor_erase(BASE, 4095) == OPRT_INVALID_PARM);
    assert(selects == count);
    assert(gd32h77x_spi_nor_erase(BASE, sizeof(flash)) == OPRT_OK && erases == 2);
    uint32_t start = BASE + 4090;
    assert(gd32h77x_spi_nor_program(start, input, sizeof(input)) == OPRT_OK && programs == 4);
    dma_corrupt = argc > 1 && !strcmp(argv[1], "mismatch");
    assert(gd32h77x_spi_nor_read(start, output, sizeof(output)) == OPRT_OK);
    assert(!memcmp(input, output, sizeof(input)) && flash[4089] == 0xff && flash[4620] == 0xff);
    assert(dma_calls == 1);
    if (dma_corrupt) {
        assert(gd32h77x_spi_nor_read(start, output, sizeof(output)) == OPRT_OK);
        assert(dma_calls == 1 && !memcmp(input, output, sizeof(input)) && !locked && !selected);
        return 0;
    }
    uint8_t unaligned[8193];
    assert(gd32h77x_spi_nor_read(BASE, unaligned + 1, 8192) == OPRT_OK);
    assert(dma_calls == 3 && !memcmp(unaligned + 1, flash, sizeof(flash)));
    dma_fail = 1;
    memset(output, 0, sizeof(output));
    assert(gd32h77x_spi_nor_read(start, output, sizeof(output)) == OPRT_OK);
    assert(dma_calls == 4 && !memcmp(input, output, sizeof(output)));
    assert(gd32h77x_spi_nor_read(start, output, sizeof(output)) == OPRT_OK && dma_calls == 4);
    block_wren = 1;
    assert(gd32h77x_spi_nor_program(BASE, input, 1) == OPRT_COM_ERROR && programs == 4);
    block_wren = 0;
    protect = 1;
    assert(gd32h77x_spi_nor_program(BASE, input, 1) == OPRT_COM_ERROR);
    fail_rx = 1;
    assert(gd32h77x_spi_nor_read(BASE, output, 1) == OPRT_COM_ERROR);
    status = 1;
    now = UINT32_MAX - 10;
    assert(gd32h77x_spi_nor_read(BASE, output, 1) == OPRT_TIMEOUT);
    assert(!locked && !selected && now < 2100);
    return 0;
}
