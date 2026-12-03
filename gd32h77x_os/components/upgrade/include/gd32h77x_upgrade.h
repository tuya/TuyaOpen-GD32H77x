/**
 * @file gd32h77x_upgrade.h
 * @brief GD32H77X ping-pong upgrade contract and engine API.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#ifndef GD32H77X_UPGRADE_H
#define GD32H77X_UPGRADE_H

#include "gd32h77x_status.h"

#include <stddef.h>
#include <stdint.h>

#define GD32H77X_OTA_MAGIC          UINT32_C(0x5459414F) /* "TYAO" */
#define GD32H77X_OTA_FORMAT_VERSION UINT32_C(1)
#define GD32H77X_OTA_RECORD_SIZE    UINT32_C(128)
#define GD32H77X_OTA_SECTOR_SIZE    UINT32_C(0x00010000)
#define GD32H77X_OTA_IMAGE_MAGIC    UINT32_C(0x484F5441) /* "HOTA" */
#define GD32H77X_OTA_IMAGE_HEADER_SIZE UINT32_C(256)
#define GD32H77X_OTA_UNION_FORMAT_VERSION UINT32_C(2)
#define GD32H77X_OTA_PATCH_MAGIC    UINT32_C(0x50544F48) /* "HOTP" */
#define GD32H77X_OTA_PATCH_VERSION  UINT32_C(1)
#define GD32H77X_OTA_SLOT_A         UINT8_C(0)
#define GD32H77X_OTA_SLOT_B         UINT8_C(1)
#define GD32H77X_OTA_SLOT_NONE      UINT8_C(0xFF)


typedef struct {
    uint32_t magic;
    uint32_t format_version;
    uint32_t header_size;
    uint32_t target_slot;
    uint32_t image_version;
    uint32_t cnvm_offset;
    uint32_t cnvm_size;
    uint32_t ecnvm_offset;
    uint32_t ecnvm_size;
    uint32_t cnvm_crc32;
    uint32_t ecnvm_crc32;
    uint32_t total_size;
    char layout_id[48];
    uint32_t reserved[39];
    uint32_t header_crc32;
} gd32h77x_ota_image_header_t;

_Static_assert(sizeof(gd32h77x_ota_image_header_t) == GD32H77X_OTA_IMAGE_HEADER_SIZE,
               "OTA image header size mismatch");
_Static_assert(offsetof(gd32h77x_ota_image_header_t, header_crc32) ==
               GD32H77X_OTA_IMAGE_HEADER_SIZE - sizeof(uint32_t),
               "OTA image header CRC must be the final field");

typedef struct {
    uint32_t magic;
    uint32_t format_version;
    uint32_t header_size;
    uint32_t base_slot;
    uint32_t patch_slot;
    uint32_t image_version;
    uint32_t patch_offset;
    uint32_t patch_size;
    uint32_t base_offset;
    uint32_t base_size;
    uint32_t patch_crc32;
    uint32_t base_crc32;
    uint32_t total_size;
    uint32_t reserved0;
    char layout_id[48];
    uint32_t reserved[37];
    uint32_t header_crc32;
} gd32h77x_ota_union_header_t;

_Static_assert(sizeof(gd32h77x_ota_union_header_t) == GD32H77X_OTA_IMAGE_HEADER_SIZE,
               "Union OTA header size mismatch");
_Static_assert(offsetof(gd32h77x_ota_union_header_t, header_crc32) ==
               GD32H77X_OTA_IMAGE_HEADER_SIZE - sizeof(uint32_t),
               "Union OTA header CRC must be the final field");

#define GD32H77X_OTA_PATCH_KIND_ECNVM_DELTA UINT8_C(0)
#define GD32H77X_OTA_PATCH_KIND_CNVM_DELTA  UINT8_C(1)
#define GD32H77X_OTA_PATCH_KIND_EXPLICIT    UINT8_C(2)

typedef struct {
    uint32_t magic;
    uint32_t format_version;
    uint32_t header_size;
    uint32_t record_count;
    uint32_t table_size;
    uint32_t base_size;
    uint32_t target_size;
    uint32_t ecnvm_delta;
    uint32_t cnvm_delta;
    uint32_t target_image_crc32;
    uint32_t target_cnvm_crc32;
    uint32_t target_ecnvm_crc32;
    uint32_t reserved[3];
    uint32_t header_crc32;
} gd32h77x_ota_patch_header_t;

_Static_assert(sizeof(gd32h77x_ota_patch_header_t) == 64U,
               "OTA patch header size mismatch");
_Static_assert(offsetof(gd32h77x_ota_patch_header_t, header_crc32) ==
               sizeof(gd32h77x_ota_patch_header_t) - sizeof(uint32_t),
               "OTA patch header CRC must be the final field");

typedef enum {
    GD32H77X_OTA_STATE_IDLE = 0,
    GD32H77X_OTA_STATE_READY = 1,
} gd32h77x_ota_state_t;

typedef struct {
    uint32_t magic;
    uint32_t format_version;
    uint32_t sequence;
    uint8_t active_slot;
    uint8_t pending_slot;
    uint8_t state;
    uint8_t reserved8;
    uint32_t cnvm_size;
    uint32_t ecnvm_size;
    uint32_t cnvm_crc32;
    uint32_t ecnvm_crc32;
    uint32_t image_version;
    uint32_t reserved[22];
    uint32_t record_crc32;
} gd32h77x_ota_metadata_t;

_Static_assert(sizeof(gd32h77x_ota_metadata_t) == GD32H77X_OTA_RECORD_SIZE,
               "OTA metadata record size mismatch");
_Static_assert(offsetof(gd32h77x_ota_metadata_t, record_crc32) ==
               GD32H77X_OTA_RECORD_SIZE - sizeof(uint32_t),
               "OTA metadata CRC must be the final field");

static inline uint32_t gd32h77x_ota_crc32_update(uint32_t crc, const uint8_t *data,
                                                 size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) ? UINT32_C(0xEDB88320) : 0U);
        }
    }
    return crc;
}

static inline uint32_t gd32h77x_ota_crc32(const uint8_t *data, size_t length)
{
    return ~gd32h77x_ota_crc32_update(UINT32_MAX, data, length);
}

static inline int gd32h77x_ota_metadata_valid(const gd32h77x_ota_metadata_t *record)
{
    if (record->magic != GD32H77X_OTA_MAGIC ||
        record->format_version != GD32H77X_OTA_FORMAT_VERSION ||
        record->active_slot > GD32H77X_OTA_SLOT_B ||
        (record->pending_slot > GD32H77X_OTA_SLOT_B &&
         record->pending_slot != GD32H77X_OTA_SLOT_NONE) ||
        record->state > GD32H77X_OTA_STATE_READY) {
        return 0;
    }
    const uint32_t crc = gd32h77x_ota_crc32((const uint8_t *)record,
                                             offsetof(gd32h77x_ota_metadata_t,
                                                      record_crc32));
    return crc == record->record_crc32;
}

static inline void gd32h77x_ota_metadata_seal(gd32h77x_ota_metadata_t *record)
{
    record->magic = GD32H77X_OTA_MAGIC;
    record->format_version = GD32H77X_OTA_FORMAT_VERSION;
    record->record_crc32 = gd32h77x_ota_crc32(
        (const uint8_t *)record, offsetof(gd32h77x_ota_metadata_t, record_crc32));
}

static inline void gd32h77x_ota_image_header_seal(gd32h77x_ota_image_header_t *header)
{
    header->magic = GD32H77X_OTA_IMAGE_MAGIC;
    header->format_version = GD32H77X_OTA_FORMAT_VERSION;
    header->header_size = GD32H77X_OTA_IMAGE_HEADER_SIZE;
    header->header_crc32 = gd32h77x_ota_crc32(
        (const uint8_t *)header, offsetof(gd32h77x_ota_image_header_t, header_crc32));
}

static inline void gd32h77x_ota_union_header_seal(gd32h77x_ota_union_header_t *header)
{
    header->magic = GD32H77X_OTA_IMAGE_MAGIC;
    header->format_version = GD32H77X_OTA_UNION_FORMAT_VERSION;
    header->header_size = GD32H77X_OTA_IMAGE_HEADER_SIZE;
    header->header_crc32 = gd32h77x_ota_crc32(
        (const uint8_t *)header, offsetof(gd32h77x_ota_union_header_t, header_crc32));
}

static inline int gd32h77x_ota_image_header_valid(
    const gd32h77x_ota_image_header_t *header)
{
    if (header->magic != GD32H77X_OTA_IMAGE_MAGIC ||
        header->format_version != GD32H77X_OTA_FORMAT_VERSION ||
        header->header_size != GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        header->target_slot > GD32H77X_OTA_SLOT_B ||
        header->cnvm_offset != GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        header->cnvm_size == 0U || header->ecnvm_size == 0U ||
        header->cnvm_size > UINT32_MAX - header->cnvm_offset ||
        header->ecnvm_offset < header->cnvm_offset + header->cnvm_size ||
        header->ecnvm_size > UINT32_MAX - header->ecnvm_offset ||
        header->total_size != header->ecnvm_offset + header->ecnvm_size) {
        return 0;
    }
    return gd32h77x_ota_crc32((const uint8_t *)header,
                              offsetof(gd32h77x_ota_image_header_t,
                                       header_crc32)) == header->header_crc32;
}

static inline int gd32h77x_ota_union_header_valid(
    const gd32h77x_ota_union_header_t *header)
{
    if (header->magic != GD32H77X_OTA_IMAGE_MAGIC ||
        header->format_version != GD32H77X_OTA_UNION_FORMAT_VERSION ||
        header->header_size != GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        header->base_slot != GD32H77X_OTA_SLOT_A ||
        header->patch_slot != GD32H77X_OTA_SLOT_B ||
        header->patch_offset != GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        header->patch_size == 0U ||
        header->base_offset < header->patch_offset + header->patch_size ||
        (header->base_offset & 31U) != 0U ||
        header->base_size < GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        header->base_size > UINT32_MAX - header->base_offset ||
        header->total_size != header->base_offset + header->base_size) {
        return 0;
    }
    return gd32h77x_ota_crc32((const uint8_t *)header,
                              offsetof(gd32h77x_ota_union_header_t,
                                       header_crc32)) == header->header_crc32;
}

static inline int gd32h77x_ota_patch_header_valid(
    const gd32h77x_ota_patch_header_t *header)
{
    if (header->magic != GD32H77X_OTA_PATCH_MAGIC ||
        header->format_version != GD32H77X_OTA_PATCH_VERSION ||
        header->header_size != sizeof(gd32h77x_ota_patch_header_t) ||
        header->table_size < sizeof(gd32h77x_ota_patch_header_t) ||
        header->base_size == 0U || header->base_size != header->target_size ||
        (header->base_size & 3U) != 0U ||
        header->ecnvm_delta == 0U || header->cnvm_delta == 0U) {
        return 0;
    }
    return gd32h77x_ota_crc32((const uint8_t *)header,
                              offsetof(gd32h77x_ota_patch_header_t,
                                       header_crc32)) == header->header_crc32;
}

static inline void gd32h77x_ota_patch_header_seal(
    gd32h77x_ota_patch_header_t *header)
{
    header->magic = GD32H77X_OTA_PATCH_MAGIC;
    header->format_version = GD32H77X_OTA_PATCH_VERSION;
    header->header_size = sizeof(gd32h77x_ota_patch_header_t);
    header->header_crc32 = gd32h77x_ota_crc32(
        (const uint8_t *)header,
        offsetof(gd32h77x_ota_patch_header_t, header_crc32));
}


gd32h77x_status_t gd32h77x_upgrade_init(void);
gd32h77x_status_t gd32h77x_upgrade_get_ability(uint32_t *image_size);
gd32h77x_status_t gd32h77x_upgrade_start(uint32_t image_size);
gd32h77x_status_t gd32h77x_upgrade_process(uint32_t total_len, uint32_t offset,
                                            const uint8_t *data, uint32_t len,
                                            uint32_t *remain_len);
gd32h77x_status_t gd32h77x_upgrade_finish(void);

#endif /* GD32H77X_UPGRADE_H */
