/**
 * @file gd32h77x_option_bytes.c
 * @brief Layout-driven CNVM option-byte provisioning.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#include "gd32h77x_option_bytes.h"

#include "gd32h77x_78x_nvmc.h"
#include "gd32h77x_console.h"
#include "gd32h77x_memory_layout.h"

#define GD32H77X_OPTION_REPAIR_MASK \
    (NVMC_OBREPCTL_EFT_DIEEN | NVMC_OBREPCTL_EFT_PORRSTREPDIS | \
     NVMC_OBREPCTL_EFT_SYSRSTREPDIS)
#define GD32H77X_OPTION_REPAIR_SAFE \
    (NVMC_OBREPCTL_EFT_PORRSTREPDIS | NVMC_OBREPCTL_EFT_SYSRSTREPDIS)

static int gd32h77x_option_repair_safe(uint32_t value)
{
    return (value & GD32H77X_OPTION_REPAIR_MASK) == GD32H77X_OPTION_REPAIR_SAFE;
}

gd32h77x_option_bytes_result_t gd32h77x_option_bytes_ensure_safe(void)
{
#if GD32H77X_LAYOUT_CNVM_REPAIR_REQUIRED_DISABLED
    const uint32_t eft = NVMC_OBREPCTL_EFT;
    const uint32_t mdf = NVMC_OBREPCTL_MDF;

    if (gd32h77x_option_repair_safe(eft) && gd32h77x_option_repair_safe(mdf)) {
        return GD32H77X_OPTION_BYTES_SAFE;
    }

    if (gd32h77x_option_repair_safe(mdf)) {
        if ((eft & NVMC_OBREPCTL_EFT_SYSRSTREPDIS) != 0U &&
            (eft & NVMC_OBREPCTL_EFT_DIEEN) == 0U) {
            gd32h77x_console_printf(
                "[option] safe MDF pending; system reset EFT=0x%08lx\r\n",
                (unsigned long)eft);
            return GD32H77X_OPTION_BYTES_RESET_REQUIRED;
        }
        gd32h77x_console_printf(
            "[option] safe MDF pending; power-cycle required EFT=0x%08lx\r\n",
            (unsigned long)eft);
        return GD32H77X_OPTION_BYTES_POWER_CYCLE_REQUIRED;
    }

    nvmc_ob_unlock();
    const nvmc_ob_state_enum state =
        nvmc_ob_repair_control_config(GD32H77X_OPTION_REPAIR_SAFE,
                                      GD32H77X_OPTION_REPAIR_MASK);
    if (state != NVMC_OB_READY ||
        !gd32h77x_option_repair_safe(NVMC_OBREPCTL_MDF)) {
        gd32h77x_console_printf(
            "[option] migration failed state=%lu EFT=0x%08lx MDF=0x%08lx\r\n",
            (unsigned long)state, (unsigned long)NVMC_OBREPCTL_EFT,
            (unsigned long)NVMC_OBREPCTL_MDF);
        return GD32H77X_OPTION_BYTES_ERROR;
    }

    if ((eft & NVMC_OBREPCTL_EFT_SYSRSTREPDIS) == 0U ||
        (eft & NVMC_OBREPCTL_EFT_DIEEN) != 0U) {
        gd32h77x_console_printf(
            "[option] safe MDF written; full power-cycle required EFT=0x%08lx\r\n",
            (unsigned long)eft);
        return GD32H77X_OPTION_BYTES_POWER_CYCLE_REQUIRED;
    }

    gd32h77x_console_printf(
        "[option] safe MDF written; system reset EFT=0x%08lx MDF=0x%08lx\r\n",
        (unsigned long)eft, (unsigned long)NVMC_OBREPCTL_MDF);
    return GD32H77X_OPTION_BYTES_RESET_REQUIRED;
#else
    return GD32H77X_OPTION_BYTES_SAFE;
#endif
}
