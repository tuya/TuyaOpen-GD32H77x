/**
 * @file gd32h77x_pcf8563.h
 * @brief NXP PCF8563 battery-backed RTC chip driver.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#ifndef GD32H77X_PCF8563_H
#define GD32H77X_PCF8563_H

#include "gd32h77x_rtc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    gd32h77x_rtc_cfg_t cfg;
} gd32h77x_pcf8563_t;

extern const gd32h77x_rtc_driver_t gd32h77x_rtc_pcf8563_driver;

gd32h77x_status_t gd32h77x_pcf8563_init(gd32h77x_pcf8563_t *device,
                                        const gd32h77x_rtc_cfg_t *cfg);
gd32h77x_status_t gd32h77x_pcf8563_get_time(gd32h77x_pcf8563_t *device,
                                            gd32h77x_rtc_datetime_t *datetime);
gd32h77x_status_t gd32h77x_pcf8563_set_time(gd32h77x_pcf8563_t *device,
                                            const gd32h77x_rtc_datetime_t *datetime);

#ifdef __cplusplus
}
#endif

#endif /* GD32H77X_PCF8563_H */
