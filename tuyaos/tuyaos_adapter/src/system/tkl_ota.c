/**
 * @file tkl_ota.c
 * @brief Tuya TKL OTA adapter for the GD32H77X upgrade engine.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#include "tkl_ota.h"

#include "gd32h77x_upgrade.h"
#include "tkl_output.h"
#include "tkl_system.h"
#include "tuya_error_code.h"

#define UPG_RET(status)                                                      \
    ((status) == GD32H77X_STATUS_OK              ? OPRT_OK :                 \
     (status) == GD32H77X_STATUS_INVALID_PARAM   ? OPRT_INVALID_PARM :       \
     (status) == GD32H77X_STATUS_NOT_READY       ? OPRT_RESOURCE_NOT_READY : \
     (status) == GD32H77X_STATUS_UNSUPPORTED     ? OPRT_NOT_SUPPORTED :      \
     (status) == GD32H77X_STATUS_TIMEOUT         ? OPRT_TIMEOUT :            \
                                                   OPRT_COM_ERROR)

OPERATE_RET tkl_ota_get_ability(uint32_t *image_size, TUYA_OTA_TYPE_E *type)
{
    if (image_size == NULL || type == NULL) {
        return OPRT_INVALID_PARM;
    }
    const OPERATE_RET rt = UPG_RET(gd32h77x_upgrade_get_ability(image_size));
    if (rt == OPRT_OK) {
        *type = TUYA_OTA_FULL;
    }
    return rt;
}

OPERATE_RET tkl_ota_start_notify(uint32_t image_size, TUYA_OTA_TYPE_E type,
                                 TUYA_OTA_PATH_E path)
{
    (void)path;
    if (type != TUYA_OTA_FULL) {
        return OPRT_INVALID_PARM;
    }
    const OPERATE_RET rt = UPG_RET(gd32h77x_upgrade_start(image_size));
    if (rt != OPRT_OK) {
        tkl_log_output("[ota] start failed rt=%d\r\n", rt);
    }
    return rt;
}

OPERATE_RET tkl_ota_data_process(TUYA_OTA_DATA_T *pack, uint32_t *remain_len)
{
    if (pack == NULL || remain_len == NULL) {
        return OPRT_INVALID_PARM;
    }
    const OPERATE_RET rt = UPG_RET(
        gd32h77x_upgrade_process(pack->total_len, pack->offset, pack->data,
                                 pack->len, remain_len));
    if (rt != OPRT_OK && pack->offset == 0U) {
        tkl_log_output("[ota] process failed rt=%d\r\n", rt);
    }
    return rt;
}

OPERATE_RET tkl_ota_end_notify(BOOL_T reset)
{
    const OPERATE_RET rt = UPG_RET(gd32h77x_upgrade_finish());
    if (rt == OPRT_OK && reset) {
        tkl_system_reset();
    }
    return rt;
}

OPERATE_RET tkl_ota_get_old_firmware_info(TUYA_OTA_FIRMWARE_INFO_T **info)
{
    (void)info;
    return OPRT_NOT_SUPPORTED;
}
