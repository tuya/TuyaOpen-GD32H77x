/**
 * @file gd32h77x_option_bytes.h
 * @brief Layout-driven CNVM option-byte provisioning.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#ifndef GD32H77X_OPTION_BYTES_H
#define GD32H77X_OPTION_BYTES_H

typedef enum {
    GD32H77X_OPTION_BYTES_SAFE = 0,
    GD32H77X_OPTION_BYTES_RESET_REQUIRED,
    GD32H77X_OPTION_BYTES_POWER_CYCLE_REQUIRED,
    GD32H77X_OPTION_BYTES_ERROR,
} gd32h77x_option_bytes_result_t;

/**
 * Ensure the CNVM repair policy required by the resolved layout is active.
 *
 * This function only migrates when the generated layout macro requires it.
 * It never uses board or chip identity checks.  A successful migration returns
 * either RESET_REQUIRED (system reset is safe) or POWER_CYCLE_REQUIRED (the old
 * system-reset repair bit was not safe).
 */
gd32h77x_option_bytes_result_t gd32h77x_option_bytes_ensure_safe(void);

#endif /* GD32H77X_OPTION_BYTES_H */
