/**
 * @file gd32h77x_rtc.h
 * @brief Platform RTC facade and backend interface.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#ifndef GD32H77X_RTC_H
#define GD32H77X_RTC_H

#include "gd32h77x_status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
} gd32h77x_rtc_datetime_t;

typedef enum {
    GD32H77X_RTC_TIME_STATUS_OK = 0,
    GD32H77X_RTC_TIME_STATUS_STOPPED,
    GD32H77X_RTC_TIME_STATUS_VOLTAGE_LOW,
    GD32H77X_RTC_TIME_STATUS_CENTURY,
    GD32H77X_RTC_TIME_STATUS_INVALID_BCD,
    GD32H77X_RTC_TIME_STATUS_UNKNOWN,
} gd32h77x_rtc_time_status_t;

typedef gd32h77x_status_t (*gd32h77x_rtc_read_regs_t)(
    void *context, uint8_t address, uint8_t reg, uint8_t *data, size_t length);
typedef gd32h77x_status_t (*gd32h77x_rtc_write_regs_t)(
    void *context, uint8_t address, uint8_t reg, const uint8_t *data, size_t length);

typedef struct {
    void *context;
    gd32h77x_rtc_read_regs_t read_regs;
    gd32h77x_rtc_write_regs_t write_regs;
} gd32h77x_rtc_bus_t;

typedef struct {
    uint8_t address;
    gd32h77x_rtc_bus_t bus;
} gd32h77x_rtc_cfg_t;

typedef struct {
    gd32h77x_status_t (*init)(const gd32h77x_rtc_cfg_t *cfg);
    gd32h77x_status_t (*deinit)(void);
    gd32h77x_status_t (*get_time)(gd32h77x_rtc_datetime_t *datetime);
    gd32h77x_rtc_time_status_t (*get_time_status)(void);
    gd32h77x_status_t (*set_time)(const gd32h77x_rtc_datetime_t *datetime);
} gd32h77x_rtc_driver_t;

gd32h77x_status_t gd32h77x_rtc_init(const gd32h77x_rtc_cfg_t *cfg);
gd32h77x_status_t gd32h77x_rtc_deinit(void);
gd32h77x_status_t gd32h77x_rtc_get_time(gd32h77x_rtc_datetime_t *datetime);
gd32h77x_rtc_time_status_t gd32h77x_rtc_get_time_status(void);
gd32h77x_status_t gd32h77x_rtc_set_time(const gd32h77x_rtc_datetime_t *datetime);

#ifdef __cplusplus
}
#endif

#endif /* GD32H77X_RTC_H */
