// Standalone SWD loader. Enter after SYSRESETREQ with the core halted.
#include "gd32h77x_78x.h"
#include "gd32h77x_78x_gpio.h"
#include "gd32h77x_78x_spi.h"
#include "gd32h77x_78x_rcu.h"
#include <stdint.h>
#include "mbedtls/sha256.h"
#ifndef RAM_BENCH
static void configure_pin(uint32_t port, uint32_t pin, uint32_t af)
{
    gpio_af_set(port, af, pin);
    gpio_mode_set(port, GPIO_MODE_AF, GPIO_PUPD_NONE, pin);
    gpio_output_options_set(port, GPIO_OTYPE_PP, GPIO_OSPEED_60MHZ, pin);
}

static void configure_bus(void)
{
#ifdef HOLD_GPIO
    rcu_periph_clock_enable(HOLD_RCU);
    if (HOLD_HIGH) GPIO_BOP(HOLD_GPIO) = HOLD_PIN;
    else GPIO_BC(HOLD_GPIO) = HOLD_PIN;
    gpio_mode_set(HOLD_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, HOLD_PIN);
#endif
    /* Same 25 MHz HXTAL and supply selection as platform startup. */
    SystemInit();
    SCB_EnableICache();
    rcu_periph_clock_enable(CS_RCU);
    GPIO_BOP(CS_GPIO) = CS_PIN;
    gpio_mode_set(CS_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, CS_PIN);
    rcu_periph_clock_enable(SCK_RCU);
    rcu_periph_clock_enable(MISO_RCU);
    rcu_periph_clock_enable(MOSI_RCU);
    rcu_periph_clock_enable(NOR_RCU);
    rcu_periph_reset_enable(NOR_RST);
    rcu_periph_reset_disable(NOR_RST);
    rcu_spi_clock_config(NOR_IDX, NOR_SOURCE);
    configure_pin(SCK_GPIO, SCK_PIN, SCK_AF);
    configure_pin(MISO_GPIO, MISO_PIN, MISO_AF);
    configure_pin(MOSI_GPIO, MOSI_PIN, MOSI_AF);
}
#endif

#if defined(RAM_BENCH) && defined(ALLOW_WRITE)
#error RAM benchmark must not program the NOR
#endif
#define REG(addr) (*(volatile uint32_t *)(addr))
#define SPI(off) REG(NOR_SPI + (off))
#define CS GPIO_BOP(CS_GPIO)
#define SIZE 16384u
#define SECTOR 4096u
#define PAGE 256u
#define DATA0 ((uint8_t *)0x20039000u)
#define DATA1 ((uint8_t *)0x240a4000u) /* AXI heap reused only after OS takeover */
#define SCAN_BLOCKS 32u
#define HASHES ((uint8_t *)0x20038100u) /* 1 KiB in the gap before DATA0 */
#define BOX ((volatile uint32_t *)0x20038000u)

#ifndef RAM_BENCH
static int wait_flag(unsigned mask)
{
    for (unsigned i = 0; i < 100000; i++) {
        unsigned status = SPI(0x14);
        if (status & 0x3e0) return 0;
        if ((status & mask) == mask) return 1;
    }
    return 0;
}

static int transfer(unsigned command, unsigned address, unsigned prefix,
                    const uint8_t *tx, uint8_t *rx, unsigned count)
{
    GPIO_BC(CS_GPIO) = CS_PIN;
    for (volatile int d = 0; d < 60; d++) {}
    SPI(0) = 0x1000;
    SPI(8) = (command == 0x13 && BOX[3] == 0xc84019) ? READ_CFG : COMMAND_CFG;
    SPI(0x18) = 0xbf8;
    SPI(4) = prefix + count;
    SPI(0) = 0x1001;
    SPI(0) |= 0x200;
    /* Keep up to four bytes in flight. Drain every response including
     * the command prefix and writes so the RX FIFO cannot overflow. */
    unsigned sent = 0;
    for (unsigned received = 0; received < prefix + count; ++received) {
        while (sent < prefix + count && sent - received < 4) {
            if (!wait_flag(2)) goto fail;
            SPI(0x20) = !sent ? command : sent < prefix ? (address >> (32 - 8 * sent)) & 255 :
                        tx ? tx[sent - prefix] : 255;
            ++sent;
        }
        if (!wait_flag(1)) goto fail;
        unsigned value = SPI(0x30);
        if (received >= prefix && rx) rx[received - prefix] = value;
    }
    if (!wait_flag(8)) goto fail;
    CS = CS_PIN;
    for (volatile int d = 0; d < 100; d++) {}
    return 1;
fail:
    CS = CS_PIN;
    for (volatile int d = 0; d < 100; d++) {}
    return 0;
}

#endif

#if defined(ALLOW_WRITE) || defined(RAM_BENCH)
static uint32_t crc(const uint8_t *ptr)
{
    unsigned value = ~0u;
    for (unsigned i = 0; i < SIZE; i++) {
        value ^= ptr[i];
        for (unsigned b = 0; b < 8; b++)
            value = (value >> 1) ^ ((0u - (value & 1)) & 0xedb88320u);
    }
    return ~value;
}
#endif

#ifndef RAM_BENCH
/* Scan only. Never reuse digests from the host or from program(). */
static int scan(unsigned addr)
{
    if (addr % (SCAN_BLOCKS * SIZE) || addr >= 0x2000000u) return 0;
    for (unsigned i = 0; i < SCAN_BLOCKS; ++i) {
        if (!transfer(0x13, addr + i * SIZE, 5, 0, DATA0, SIZE) ||
            mbedtls_sha256(DATA0, SIZE, HASHES + 32 * i, 0)) return 0;
    }
    return 1;
}

static int ready(void)
{
    uint8_t status;
    for (unsigned i = 0; i < 500000; i++) {
        if (!transfer(5, 0, 1, 0, &status, 1)) return 0;
        if (!(status & 1)) return 1;
    }
    return 0;
}

#ifdef ALLOW_WRITE
static int change(unsigned addr, const uint8_t *page)
{
    uint8_t status;
    return transfer(6, 0, 1, 0, 0, 0) && transfer(5, 0, 1, 0, &status, 1) &&
           (status & 2) && transfer(page ? 0x12 : 0x21, addr, 5, page, 0, page ? PAGE : 0) && ready();
}

static int program(unsigned addr, const uint8_t *data)
{
    uint8_t buf[SECTOR];
    for (unsigned i = 0; i < SIZE; i += SECTOR) {
        int same = 1, blank = 1;
        if (!transfer(0x13, addr+i, 5, 0, buf, SECTOR)) return 0;
        for (unsigned j = 0; j < SECTOR; j++) {
            if (buf[j] != data[i+j]) same = 0;
            if (buf[j] != 255) blank = 0;
        }
        if (same) continue;
        if (!blank && !change(addr+i, 0)) return 0;
        for (unsigned j = 0; j < SECTOR; j += PAGE) {
            unsigned k = 0;
            while (k < PAGE && data[i+j+k] == 255) k++;
            if (k < PAGE && !change(addr+i+j, data+i+j)) return 0;
        }
        if (!transfer(0x13, addr+i, 5, 0, buf, SECTOR)) return 0;
        for (unsigned j = 0; j < SECTOR; j++)
            if (buf[j] != data[i+j]) return 0;
    }
    return 1;
}
#endif

#endif

/* SWD writes bypass the Cortex-M7 D-cache. Retire old heap lines once
 * before the host starts, then invalidate the AXI slot before consuming it.
 * The CPU only reads this slot. Both endpoints are cache-line aligned. */
static void sync_slot(unsigned reg)
{
    if (!(REG(0xe000ed14u) & (1u << 16))) return;
    __asm volatile("dsb" ::: "memory");
    for (unsigned i = 0; i < SIZE; i += 32) REG(reg) = (uintptr_t)(DATA1 + i);
    __asm volatile("dsb; isb" ::: "memory");
}

__attribute__((section(".entry"), noreturn)) void entry(void)
{
    REG(0xe000e010) = 0;
    sync_slot(0xe000ef70u); /* DCCIMVAC */
#ifdef RAM_BENCH
    /* Only used by the RAM overlap test. No NOR access. */
    REG(0xe000edfcu) |= 1u << 24;
    REG(0xe0001000u) |= 1u;
    BOX[3] = 0x42454e43;
#else
    configure_bus();
    SPI(0) = 0x1000;
    SPI(8) = COMMAND_CFG;
    SPI(12) = 0x04400000;
    SPI(0) = 0x1001;
    uint8_t id[3];
    BOX[3] = 0;
    int awake = transfer(0xab, 0, 1, 0, 0, 0);
    for (volatile unsigned delay = 0; delay < 64000; ++delay) {}
    if (awake && ready() && transfer(0x9f, 0, 1, 0, id, 3))
        BOX[3] = (id[0]<<16) | (id[1]<<8) | id[2];
    const uint32_t detected = BOX[3];
    const int supported = NOR_SUPPORTED(detected);
#endif
    __asm volatile("dmb" ::: "memory");
    BOX[0] = 0;
    for (;;) {
        unsigned cmd = BOX[0];
        if (cmd == 0 || cmd == ~0u) continue;
        __asm volatile("dmb" ::: "memory");
        unsigned addr = BOX[1];
        int ok = 0;
#ifndef RAM_BENCH
        if (cmd == 4) {
            ok = supported && scan(addr);
            BOX[1] = ~addr;
            __asm volatile("dmb" ::: "memory");
            BOX[0] = ok ? 0 : ~0u;
            continue;
        }
#endif
        uint8_t *data = cmd == 3 ? DATA1 : DATA0;
        if (cmd == 3) sync_slot(0xe000ef5cu); /* DCIMVAC */
        if (!(addr % SIZE) && addr < 0x2000000) {
#ifdef RAM_BENCH
            if ((cmd == 2 || cmd == 3) && BOX[12] == ~(addr ^ cmd) && BOX[2] == crc(data)) {
                unsigned start = REG(0xe0001004u);
                while ((unsigned)(REG(0xe0001004u) - start) < BOX[13]) {}
                ok = 1;
            }
#else
            if (supported) {
                if (cmd == 1) ok = transfer(0x13, addr, 5, 0, data, SIZE);
#ifdef ALLOW_WRITE
                if ((cmd == 2 || cmd == 3) && BOX[12] == ~(addr ^ cmd) && BOX[2] == crc(data))
                    ok = program(addr, data);
#endif
            }
#endif
        }
        if (mbedtls_sha256(data, SIZE, (uint8_t *)(BOX+4), 0)) ok = 0;
        __asm volatile("dmb" ::: "memory");
        BOX[0] = ok ? 0 : ~0u;
    }
}
