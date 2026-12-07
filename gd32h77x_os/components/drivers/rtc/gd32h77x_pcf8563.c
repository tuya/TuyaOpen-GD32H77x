/**
 * @file gd32h77x_pcf8563.c
 * @brief NXP PCF8563 battery-backed RTC chip driver.
 *
 * The driver owns only the PCF8563 register protocol. The I2C transport is
 * supplied by the caller through gd32h77x_rtc_bus_t so this component
 * does not depend on TuyaOS TKL.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#include "gd32h77x_pcf8563.h"

#include "gd32h77x_config.h"

#include <stdbool.h>
#include <string.h>

#if defined(ENABLE_GD32H77X_RTC_PCF8563) && (ENABLE_GD32H77X_RTC_PCF8563 == 1)

#define PCF8563_REG_CONTROL1          0x00U
#define PCF8563_REG_CLKOUT_CONTROL    0x0DU
#define PCF8563_TIMER_DISABLED_1_MIN  0x03U
#define PCF8563_CONTROL1_STOP         0x20U
#define PCF8563_SECONDS_VOLTAGE_LOW   0x80U
#define PCF8563_MONTH_CENTURY         0x80U

static gd32h77x_rtc_time_status_t s_time_status = GD32H77X_RTC_TIME_STATUS_OK;

static uint8_t __from_bcd(uint8_t value)
{
    uint8_t tens = value >> 4;
    uint8_t units = value & 0x0FU;
    return tens <= 9U && units <= 9U ? (uint8_t)(tens * 10U + units) : UINT8_MAX;
}

static uint8_t __to_bcd(uint8_t value)
{
    return (uint8_t)(((value / 10U) << 4U) | (value % 10U));
}

static bool __is_leap_year(uint16_t year)
{
    return (year % 4U == 0U && year % 100U != 0U) || year % 400U == 0U;
}

static uint8_t __days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t days[] = {31U, 28U, 31U, 30U, 31U, 30U,
                                   31U, 31U, 30U, 31U, 30U, 31U};
    if (month < 1U || month > 12U) return 0U;
    return month == 2U && __is_leap_year(year) ? 29U : days[month - 1U];
}

static bool __valid_datetime(const gd32h77x_rtc_datetime_t *datetime)
{
    return datetime != NULL && datetime->year >= 2000U && datetime->year <= 2099U &&
           datetime->month >= 1U && datetime->month <= 12U && datetime->day >= 1U &&
           datetime->day <= __days_in_month(datetime->year, datetime->month) &&
           datetime->weekday <= 6U && datetime->hour <= 23U && datetime->minute <= 59U &&
           datetime->second <= 59U;
}

static gd32h77x_status_t __start_clock(gd32h77x_pcf8563_t *device)
{
    const uint8_t control1 = 0x00U;
    return device->cfg.bus.write_regs(device->cfg.bus.context, device->cfg.address,
                                      PCF8563_REG_CONTROL1, &control1, sizeof(control1));
}

static gd32h77x_status_t __disable_unused_outputs(gd32h77x_pcf8563_t *device)
{
    const uint8_t config[] = {0x00U, PCF8563_TIMER_DISABLED_1_MIN};
    return device->cfg.bus.write_regs(device->cfg.bus.context, device->cfg.address,
                                      PCF8563_REG_CLKOUT_CONTROL, config, sizeof(config));
}

gd32h77x_status_t gd32h77x_pcf8563_init(gd32h77x_pcf8563_t *device,
                                        const gd32h77x_rtc_cfg_t *cfg)
{
    if (device == NULL || cfg == NULL || cfg->address == 0U || cfg->bus.read_regs == NULL ||
        cfg->bus.write_regs == NULL) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    memcpy(&device->cfg, cfg, sizeof(device->cfg));
    gd32h77x_status_t status = __start_clock(device);
    if (status != GD32H77X_STATUS_OK) return status;
    return __disable_unused_outputs(device);
}

gd32h77x_status_t gd32h77x_pcf8563_get_time(gd32h77x_pcf8563_t *device,
                                            gd32h77x_rtc_datetime_t *datetime)
{
    uint8_t raw[9];
    gd32h77x_status_t status;
    uint8_t month;
    uint8_t year;

    if (device == NULL || datetime == NULL) return GD32H77X_STATUS_INVALID_PARAM;
    s_time_status = GD32H77X_RTC_TIME_STATUS_UNKNOWN;

    status = device->cfg.bus.read_regs(device->cfg.bus.context, device->cfg.address,
                                       PCF8563_REG_CONTROL1, raw, sizeof(raw));
    if (status != GD32H77X_STATUS_OK) return status;

    if ((raw[0] & PCF8563_CONTROL1_STOP) != 0U ||
        (raw[2] & PCF8563_SECONDS_VOLTAGE_LOW) != 0U ||
        (raw[7] & PCF8563_MONTH_CENTURY) != 0U) {
        if ((raw[0] & PCF8563_CONTROL1_STOP) != 0U) {
            s_time_status = GD32H77X_RTC_TIME_STATUS_STOPPED;
        } else if ((raw[2] & PCF8563_SECONDS_VOLTAGE_LOW) != 0U) {
            s_time_status = GD32H77X_RTC_TIME_STATUS_VOLTAGE_LOW;
        } else {
            s_time_status = GD32H77X_RTC_TIME_STATUS_CENTURY;
        }
        return GD32H77X_STATUS_NOT_READY;
    }

    month = __from_bcd(raw[7] & 0x1FU);
    year = __from_bcd(raw[8]);
    gd32h77x_rtc_datetime_t parsed = {
        .year = (uint16_t)(2000U + year),
        .month = month,
        .day = __from_bcd(raw[5] & 0x3FU),
        .weekday = raw[6] & 0x07U,
        .hour = __from_bcd(raw[4] & 0x3FU),
        .minute = __from_bcd(raw[3] & 0x7FU),
        .second = __from_bcd(raw[2] & 0x7FU),
    };
    if (year == UINT8_MAX || !__valid_datetime(&parsed)) {
        s_time_status = GD32H77X_RTC_TIME_STATUS_INVALID_BCD;
        return GD32H77X_STATUS_IO_ERROR;
    }

    s_time_status = GD32H77X_RTC_TIME_STATUS_OK;
    *datetime = parsed;
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_pcf8563_set_time(gd32h77x_pcf8563_t *device,
                                            const gd32h77x_rtc_datetime_t *datetime)
{
    gd32h77x_status_t status;

    if (device == NULL || !__valid_datetime(datetime)) return GD32H77X_STATUS_INVALID_PARAM;

    const uint8_t raw[] = {
        0x00U,
        0x00U,
        __to_bcd(datetime->second),
        __to_bcd(datetime->minute),
        __to_bcd(datetime->hour),
        __to_bcd(datetime->day),
        datetime->weekday,
        __to_bcd(datetime->month),
        __to_bcd((uint8_t)(datetime->year - 2000U)),
    };
    status = device->cfg.bus.write_regs(device->cfg.bus.context, device->cfg.address,
                                        PCF8563_REG_CONTROL1, raw, sizeof(raw));
    if (status != GD32H77X_STATUS_OK) return status;
    return __disable_unused_outputs(device);
}

static gd32h77x_pcf8563_t s_pcf8563;

static gd32h77x_status_t __pcf8563_driver_init(const gd32h77x_rtc_cfg_t *cfg)
{
    return gd32h77x_pcf8563_init(&s_pcf8563, cfg);
}

static gd32h77x_status_t __pcf8563_driver_deinit(void)
{
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t __pcf8563_driver_get_time(gd32h77x_rtc_datetime_t *datetime)
{
    return gd32h77x_pcf8563_get_time(&s_pcf8563, datetime);
}

static gd32h77x_rtc_time_status_t __pcf8563_driver_get_time_status(void)
{
    return s_time_status;
}

static gd32h77x_status_t __pcf8563_driver_set_time(const gd32h77x_rtc_datetime_t *datetime)
{
    return gd32h77x_pcf8563_set_time(&s_pcf8563, datetime);
}

const gd32h77x_rtc_driver_t gd32h77x_rtc_pcf8563_driver = {
    .init = __pcf8563_driver_init,
    .deinit = __pcf8563_driver_deinit,
    .get_time = __pcf8563_driver_get_time,
    .get_time_status = __pcf8563_driver_get_time_status,
    .set_time = __pcf8563_driver_set_time,
};

#endif /* ENABLE_GD32H77X_RTC_PCF8563 */
