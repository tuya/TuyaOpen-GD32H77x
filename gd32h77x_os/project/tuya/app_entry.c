/**
 * @file app_entry.c
 * @brief Default TuyaOpen application entry for GD32H77X.
 *
 * Platform-specific projects provide their own app_entry and do not compile
 * this file. Generic TuyaOpen applications use this adapter to reach their
 * tuya_app_main().
 */
#include "gd32h77x_78x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "tkl_output.h"
#include "tkl_memory.h"
#include "gd32h77x_config.h"
#include "at_device.h"
#if ENABLE_GD32H77X_SPI_NOR
#include "gd32h77x_spi_nor.h"

static void start_spi_nor(void)
{
    const gd32h77x_spi_nor_config_t bus = {
        .port = GD32H77X_SPI_NOR_NUMBER,
        .clk = GD32H77X_SPI_NOR_SCK_NUM,
        .miso = GD32H77X_SPI_NOR_MISO_NUM,
        .mosi = GD32H77X_SPI_NOR_MOSI_NUM,
        .cs = GD32H77X_SPI_NOR_CS_NUM,
        .hz = GD32H77X_SPI_NOR_CLOCK_HZ,
        .dma_read_hz = GD32H77X_SPI_NOR_DMA_READ_CLOCK_HZ,
    };
    gd32h77x_spi_nor_info_t info = {0};
    OPERATE_RET rc = gd32h77x_spi_nor_init(&bus, &info);
    tkl_log_output("SPI NOR JEDEC=%06lx size=%lu ret=%d\r\n",
                   (unsigned long)info.jedec_id, (unsigned long)info.size, (int)rc);
}
#endif

#define AT_WARMUP_TIMEOUT_MS 10000U
#define AT_WARMUP_TASK_STACK_WORDS 1024U
#define AT_WARMUP_TASK_PRIORITY 5U

#if (defined(ENABLE_GD32H77X_AT_TRANSPORT_SPI) && (ENABLE_GD32H77X_AT_TRANSPORT_SPI == 1)) || \
    (defined(ENABLE_GD32H77X_AT_TRANSPORT_UART) && (ENABLE_GD32H77X_AT_TRANSPORT_UART == 1))
static void at_warmup_task(void *argument)
{
    (void)argument;
    at_status_t status = at_device_negotiate(AT_WARMUP_TIMEOUT_MS);
    tkl_log_output("[AT] early warmup status=%ld\r\n", (long)status);
    vTaskDelete(NULL);
}

static void start_at_warmup(void)
{
    xTaskCreate(at_warmup_task, "at_warmup", AT_WARMUP_TASK_STACK_WORDS,
                NULL, AT_WARMUP_TASK_PRIORITY, NULL);
}
#else
static void start_at_warmup(void)
{
}
#endif

#if ENABLE_GD32H77X_CPU_STATS
#include "timers.h"

static uint64_t previous_cycles;
static uint64_t previous_idle;

static void cpu_stats_timer(TimerHandle_t timer)
{
    (void)timer;
    taskENTER_CRITICAL();
    uint64_t idle = ulTaskGetIdleRunTimeCounter();
    uint64_t now = gd32h77x_runtime_cycles();
    taskEXIT_CRITICAL();

    uint64_t elapsed = now - previous_cycles;
    /* A delayed auto-reload timer can invoke callbacks back to back. */
    if (elapsed < SystemCoreClock / 2U) return;
    uint64_t idle_cycles = idle - previous_idle;
    previous_cycles = now;
    previous_idle = idle;

    if (idle_cycles > elapsed) idle_cycles = elapsed;
    unsigned idle_tenths = (unsigned)((idle_cycles * 1000U + elapsed / 2U) / elapsed);
    unsigned busy_tenths = 1000U - idle_tenths;
    unsigned window_ms = (unsigned)(elapsed / (SystemCoreClock / 1000U));
    tkl_log_output("[CPU] window_ms=%u busy=%u.%u%% idle=%u.%u%%\r\n",
                   window_ms, busy_tenths / 10U, busy_tenths % 10U,
                   idle_tenths / 10U, idle_tenths % 10U);
}

static void start_cpu_stats(void)
{
    TimerHandle_t timer = xTimerCreate("cpu_stats", pdMS_TO_TICKS(1000U), pdTRUE, NULL, cpu_stats_timer);
    if (timer != NULL) {
        taskENTER_CRITICAL();
        previous_idle = ulTaskGetIdleRunTimeCounter();
        previous_cycles = gd32h77x_runtime_cycles();
        taskEXIT_CRITICAL();
        if (xTimerStart(timer, 0U) == pdPASS) return;
        (void)xTimerDelete(timer, portMAX_DELAY);
    }
    tkl_log_output("[CPU] sampling timer unavailable\r\n");
}
#endif

extern void tuya_app_main(void);

__attribute__((weak)) void tuya_app_early_init(void)
{
}

void app_entry(void *argument)
{
    (void)argument;
    tkl_log_output("%s (%s): FreeRTOS %s, CPU %lu Hz, CPUID %08lx\r\n",
                   GD32H77X_CONFIG_CHIP, GD32H77X_CONFIG_BOARD,
                   tskKERNEL_VERSION_NUMBER,
                   (unsigned long)SystemCoreClock, (unsigned long)SCB->CPUID);
#if defined(ENABLE_GD32H77X_PSRAM) && (ENABLE_GD32H77X_PSRAM == 1)
    OPERATE_RET psram_rt = tkl_system_psram_init();
    if (psram_rt != OPRT_OK) {
        tkl_log_output("[PSRAM] platform init failed rt=%d\r\n", psram_rt);
    }
#endif
#if ENABLE_GD32H77X_SPI_NOR
    start_spi_nor();
#endif
    start_at_warmup();
    tuya_app_early_init();
#if ENABLE_GD32H77X_CPU_STATS
    start_cpu_stats();
#endif
    tuya_app_main();
    vTaskDelete(NULL);
}
