/**
 * @file gd32h77x_rtc.c
 * @brief Platform RTC facade with compile-time backend selection.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#include "gd32h77x_rtc.h"

#include "gd32h77x_config.h"

#include <stdbool.h>

#if defined(ENABLE_GD32H77X_RTC_PCF8563) && (ENABLE_GD32H77X_RTC_PCF8563 == 1)

#if defined(ENABLE_GD32H77X_RTC_PCF8563) && (ENABLE_GD32H77X_RTC_PCF8563 == 1)
#include "gd32h77x_pcf8563.h"
static const gd32h77x_rtc_driver_t *s_rtc_driver = &gd32h77x_rtc_pcf8563_driver;
#else
#error "ENABLE_RTC is set but no GD32H77X RTC backend is selected"
#endif

static bool s_rtc_initialized;

gd32h77x_status_t gd32h77x_rtc_init(const gd32h77x_rtc_cfg_t *cfg)
{
    if (cfg == NULL || s_rtc_driver == NULL || s_rtc_driver->init == NULL) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (s_rtc_initialized) return GD32H77X_STATUS_OK;

    gd32h77x_status_t status = s_rtc_driver->init(cfg);
    if (status == GD32H77X_STATUS_OK) s_rtc_initialized = true;
    return status;
}

gd32h77x_status_t gd32h77x_rtc_deinit(void)
{
    if (!s_rtc_initialized) return GD32H77X_STATUS_OK;
    if (s_rtc_driver == NULL || s_rtc_driver->deinit == NULL) {
        return GD32H77X_STATUS_UNSUPPORTED;
    }

    gd32h77x_status_t status = s_rtc_driver->deinit();
    if (status == GD32H77X_STATUS_OK) s_rtc_initialized = false;
    return status;
}

gd32h77x_status_t gd32h77x_rtc_get_time(gd32h77x_rtc_datetime_t *datetime)
{
    if (!s_rtc_initialized || datetime == NULL || s_rtc_driver->get_time == NULL) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return s_rtc_driver->get_time(datetime);
}

gd32h77x_rtc_time_status_t gd32h77x_rtc_get_time_status(void)
{
    if (!s_rtc_initialized || s_rtc_driver == NULL || s_rtc_driver->get_time_status == NULL) {
        return GD32H77X_RTC_TIME_STATUS_UNKNOWN;
    }
    return s_rtc_driver->get_time_status();
}

gd32h77x_status_t gd32h77x_rtc_set_time(const gd32h77x_rtc_datetime_t *datetime)
{
    if (!s_rtc_initialized || datetime == NULL || s_rtc_driver->set_time == NULL) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return s_rtc_driver->set_time(datetime);
}

#endif /* ENABLE_GD32H77X_RTC_PCF8563 */
