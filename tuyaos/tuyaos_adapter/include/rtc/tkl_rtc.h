/**
 * @file tkl_rtc.h
 * @brief Common process - adapter the rtc api
 * @version 0.1
 * @date 2021-08-06
 *
 * @copyright Copyright 2020-2021 Tuya Inc. All Rights Reserved.
 */
#ifndef __TKL_RTC_H__
#define __TKL_RTC_H__

#include "tuya_cloud_types.h"

#ifdef __cplusplus
extern "C" {
#endif

OPERATE_RET tkl_rtc_init(void);
OPERATE_RET tkl_rtc_deinit(void);
OPERATE_RET tkl_rtc_time_set(TIME_T time_sec);
OPERATE_RET tkl_rtc_time_get(TIME_T *time_sec);

#ifdef __cplusplus
}
#endif

#endif /* __TKL_RTC_H__ */
