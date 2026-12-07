/**
 * @file tkl_rtc.c
 * @brief GD32H77X external PCF8563 RTC adapter.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#include "tkl_rtc.h"

#include "gd32h77x_config.h"
#include "gd32h77x_rtc.h"
#include "tal_api.h"
#include "tkl_i2c.h"
#include "tuya_error_code.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(ENABLE_RTC) && (ENABLE_RTC == 1)

#if defined(ENABLE_GD32H77X_RTC_PCF8563) && (ENABLE_GD32H77X_RTC_PCF8563 == 1)

#define RTC_I2C_SPEED TUYA_IIC_BUS_SPEED_100K

typedef struct {
    TUYA_I2C_NUM_E port;
    uint8_t address;
} rtc_bus_context_t;

static rtc_bus_context_t s_rtc_bus;
static bool s_rtc_initialized;
static bool s_rtc_invalid_logged;

static gd32h77x_status_t __map_operate_ret(OPERATE_RET result)
{
    switch (result) {
    case OPRT_OK:
        return GD32H77X_STATUS_OK;
    case OPRT_INVALID_PARM:
        return GD32H77X_STATUS_INVALID_PARAM;
    case OPRT_TIMEOUT:
        return GD32H77X_STATUS_TIMEOUT;
    default:
        return GD32H77X_STATUS_IO_ERROR;
    }
}

static OPERATE_RET __map_status(gd32h77x_status_t status)
{
    switch (status) {
    case GD32H77X_STATUS_OK:
        return OPRT_OK;
    case GD32H77X_STATUS_INVALID_PARAM:
        return OPRT_INVALID_PARM;
    case GD32H77X_STATUS_TIMEOUT:
        return OPRT_TIMEOUT;
    case GD32H77X_STATUS_NOT_READY:
        return OPRT_COM_ERROR;
    default:
        return OPRT_COM_ERROR;
    }
}

static gd32h77x_status_t __rtc_write_regs(void *context, uint8_t address, uint8_t reg,
                                          const uint8_t *data, size_t length)
{
    rtc_bus_context_t *bus = context;
    uint8_t buffer[16];

    if (bus == NULL || data == NULL || length + 1U > sizeof(buffer)) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    buffer[0] = reg;
    memcpy(&buffer[1], data, length);
    return __map_operate_ret(tkl_i2c_master_send(bus->port, address, buffer, length + 1U, FALSE));
}

static gd32h77x_status_t __rtc_read_regs(void *context, uint8_t address, uint8_t reg,
                                         uint8_t *data, size_t length)
{
    rtc_bus_context_t *bus = context;
    OPERATE_RET result;

    if (bus == NULL || data == NULL || length == 0U) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    result = tkl_i2c_master_send(bus->port, address, &reg, sizeof(reg), TRUE);
    if (result != OPRT_OK) return __map_operate_ret(result);
    return __map_operate_ret(tkl_i2c_master_receive(bus->port, address, data, length, FALSE));
}

static int64_t __days_from_civil(int year, unsigned month, unsigned day)
{
    year -= month <= 2U;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = (unsigned)(year - era * 400);
    const unsigned adjusted_month = month > 2U ? month - 3U : month + 9U;
    const unsigned day_of_year = (153U * adjusted_month + 2U) / 5U + day - 1U;
    const unsigned day_of_era = year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return (int64_t)era * 146097 + (int64_t)day_of_era - 719468;
}

static void __civil_from_days(int64_t days, int *year, unsigned *month, unsigned *day)
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned day_of_era = (unsigned)(days - era * 146097);
    const unsigned year_of_era = (day_of_era - day_of_era / 1460U + day_of_era / 36524U -
                                  day_of_era / 146096U) / 365U;
    int y = (int)year_of_era + (int)era * 400;
    const unsigned day_of_year = day_of_era - (365U * year_of_era + year_of_era / 4U - year_of_era / 100U);
    const unsigned month_prime = (5U * day_of_year + 2U) / 153U;
    const unsigned d = day_of_year - (153U * month_prime + 2U) / 5U + 1U;
    const unsigned m = month_prime < 10U ? month_prime + 3U : month_prime - 9U;
    y += m <= 2U;
    *year = y;
    *month = m;
    *day = d;
}

static TIME_T __datetime_to_time(const gd32h77x_rtc_datetime_t *datetime)
{
    int64_t days = __days_from_civil(datetime->year, datetime->month, datetime->day);
    return (TIME_T)(days * 86400 + datetime->hour * 3600 + datetime->minute * 60 + datetime->second);
}

static void __time_to_datetime(TIME_T time, gd32h77x_rtc_datetime_t *datetime)
{
    int64_t days = time / 86400;
    uint32_t seconds = time % 86400U;
    int year;
    unsigned month;
    unsigned day;

    __civil_from_days(days, &year, &month, &day);
    datetime->year = (uint16_t)year;
    datetime->month = (uint8_t)month;
    datetime->day = (uint8_t)day;
    datetime->weekday = (uint8_t)((days + 4) % 7);
    datetime->hour = (uint8_t)(seconds / 3600U);
    datetime->minute = (uint8_t)((seconds % 3600U) / 60U);
    datetime->second = (uint8_t)(seconds % 60U);
}

OPERATE_RET tkl_rtc_init(void)
{
    if (s_rtc_initialized) return OPRT_OK;
    s_rtc_invalid_logged = false;

    const TUYA_IIC_BASE_CFG_T i2c_cfg = {
        .role = TUYA_IIC_MODE_MASTER,
        .speed = RTC_I2C_SPEED,
        .addr_width = TUYA_IIC_ADDRESS_7BIT,
    };
    s_rtc_bus.port = (TUYA_I2C_NUM_E)GD32H77X_RTC_I2C_NUM;
    s_rtc_bus.address = (uint8_t)GD32H77X_RTC_I2C_ADDR;

    OPERATE_RET result = tkl_i2c_init(s_rtc_bus.port, &i2c_cfg);
    if (result != OPRT_OK) return result;

    const gd32h77x_rtc_cfg_t cfg = {
        .address = s_rtc_bus.address,
        .bus = {
            .context = &s_rtc_bus,
            .read_regs = __rtc_read_regs,
            .write_regs = __rtc_write_regs,
        },
    };
    result = __map_status(gd32h77x_rtc_init(&cfg));
    if (result != OPRT_OK) {
        (void)tkl_i2c_deinit(s_rtc_bus.port);
        return result;
    }
    s_rtc_initialized = true;
    return OPRT_OK;
}

OPERATE_RET tkl_rtc_deinit(void)
{
    if (!s_rtc_initialized) return OPRT_OK;
    OPERATE_RET result = __map_status(gd32h77x_rtc_deinit());
    if (result == OPRT_OK) s_rtc_initialized = false;
    OPERATE_RET i2c_result = tkl_i2c_deinit(s_rtc_bus.port);
    return result == OPRT_OK ? i2c_result : result;
}

OPERATE_RET tkl_rtc_time_set(TIME_T time_sec)
{
    if (!s_rtc_initialized) return OPRT_COM_ERROR;

    gd32h77x_rtc_datetime_t datetime;
    __time_to_datetime(time_sec, &datetime);
    return __map_status(gd32h77x_rtc_set_time(&datetime));
}

OPERATE_RET tkl_rtc_time_get(TIME_T *time_sec)
{
    if (!s_rtc_initialized || time_sec == NULL) return OPRT_INVALID_PARM;

    gd32h77x_rtc_datetime_t datetime;
    gd32h77x_status_t status = gd32h77x_rtc_get_time(&datetime);
    OPERATE_RET result = __map_status(status);
    if (result == OPRT_OK) {
        s_rtc_invalid_logged = false;
    } else if (!s_rtc_invalid_logged) {
        switch (gd32h77x_rtc_get_time_status()) {
        case GD32H77X_RTC_TIME_STATUS_STOPPED:
            PR_WARN("RTC time invalid: oscillator stopped");
            break;
        case GD32H77X_RTC_TIME_STATUS_VOLTAGE_LOW:
            PR_WARN("RTC time invalid: voltage low");
            break;
        case GD32H77X_RTC_TIME_STATUS_CENTURY:
            PR_WARN("RTC time invalid: century bit set");
            break;
        case GD32H77X_RTC_TIME_STATUS_INVALID_BCD:
            PR_ERR("RTC time invalid: bad BCD/date");
            break;
        default:
            PR_ERR("RTC time read failed: %d", result);
            break;
        }
        s_rtc_invalid_logged = true;
    }
    if (result == OPRT_OK) *time_sec = __datetime_to_time(&datetime);
    return result;
}

#else
#error "ENABLE_RTC is set but no GD32H77X RTC chip driver is selected"
#endif /* ENABLE_GD32H77X_RTC_PCF8563 */

#endif /* ENABLE_RTC */
