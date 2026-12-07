/**
 * @file main.c
 * @brief GD32H77x platform bring-up and FreeRTOS adaptation.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#include "gd32h77x_78x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "gd32h77x_platform.h"
#include "gd32h77x_cnvm.h"
#include "gd32h77x_ecnvm.h"
#include "gd32h77x_status.h"
#include "gd32h77x_upgrade.h"
#include "gd32h77x_option_bytes.h"

extern void app_entry(void *argument);
extern uint32_t __vector_base[];

int main(void)
{
    /* SystemInit uses the vendor CNVM base.  OTA slot B is linked at a
     * different CNVM offset, so install the linker-selected vector base
     * before any interrupt or RTOS code can run. */
    SCB->VTOR = (uint32_t)(uintptr_t)__vector_base;
    __DSB();
    __ISB();
    /* The boot flow used by packaged images can enter main() without running
     * the application's SystemInit(), so enable CP10/CP11 here as well.  The
     * newlib routines referenced by logging contain VFP instructions. */
#if (__FPU_PRESENT == 1)
    SCB->CPACR |= (uint32_t)((0x03U << 10U * 2U) | (0x03U << 11U * 2U));
    __DSB();
    __ISB();
#endif

    /* Application .text/.rodata execute from ECNVM on GD32H779V_START.
     * ECNVM has a high instruction-fetch latency; without I-Cache, tight
     * software crypto loops in mbedTLS run several times slower. Keep D-Cache
     * disabled here because UART/DMA buffers require explicit coherency work. */
#if defined(__ICACHE_PRESENT) && (__ICACHE_PRESENT == 1U)
    SCB_EnableICache();
#endif
    gd32h77x_platform_init();
    const gd32h77x_option_bytes_result_t option_result =
        gd32h77x_option_bytes_ensure_safe();
    if (option_result == GD32H77X_OPTION_BYTES_RESET_REQUIRED) {
        __DSB();
        NVIC_SystemReset();
    }
    if (option_result == GD32H77X_OPTION_BYTES_POWER_CYCLE_REQUIRED) {
        gd32h77x_platform_panic("CNVM option bytes require a full power cycle");
    }
    if (option_result == GD32H77X_OPTION_BYTES_ERROR) {
        gd32h77x_platform_panic("CNVM option-byte migration failed");
    }
    if (gd32h77x_upgrade_init() != GD32H77X_STATUS_OK) {
        gd32h77x_platform_panic("upgrade initialization failed");
    }
    if (gd32h77x_cnvm_init() != GD32H77X_STATUS_OK) {
        gd32h77x_platform_panic("CNVM initialization failed");
    }
    if (gd32h77x_ecnvm_is_present() && gd32h77x_ecnvm_init() != GD32H77X_STATUS_OK) {
        gd32h77x_platform_panic("ECNVM initialization failed");
    }
    configASSERT(xTaskCreate(app_entry, "app_entry", 2048, NULL, 4, NULL) == pdPASS);
    vTaskStartScheduler();
    gd32h77x_platform_panic("scheduler returned");
    return 1;
}
