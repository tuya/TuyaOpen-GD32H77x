/**
 * @file gd32h77x_upgrade.c
 * @brief GD32H77X ping-pong upgrade engine.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#include "gd32h77x_cnvm.h"
#include "gd32h77x_ecnvm.h"
#include "gd32h77x_memory_layout.h"
#include "gd32h77x_upgrade.h"
#include "gd32h77x_status.h"
#include "gd32h77x_78x_nvmc.h"
#include "gd32h77x_console.h"
#include "FreeRTOS.h"

#include <stdbool.h>
#include <string.h>

#if defined(GD32H77X_ECNVM_STAGING_BASE) && \
    defined(GD32H77X_ECNVM_STAGING_SIZE) && \
    defined(GD32H77X_SCRATCH_BASE) && defined(GD32H77X_SCRATCH_SIZE)

#define GD32H77X_UPGRADE_PREFERRED_WRITE_UNIT (64U * 1024U)
#define GD32H77X_UPGRADE_FALLBACK_WRITE_UNIT UINT32_C(4096)
#define GD32H77X_UPGRADE_FLASH_CHUNK UINT32_C(4096)
#define GD32H77X_UPGRADE_PROGRAM_ALIGN UINT32_C(32)
#define GD32H77X_UPGRADE_PATCH_CACHE_SIZE UINT32_C(256)
#define UPG_LOG(fmt, ...) gd32h77x_console_printf("[upgrade] " fmt "\r\n", ##__VA_ARGS__)

typedef enum {
    GD32H77X_UPGRADE_FORMAT_NONE = 0,
    GD32H77X_UPGRADE_FORMAT_SLOT = 1,
    GD32H77X_UPGRADE_FORMAT_UNION = 2,
} gd32h77x_upgrade_format_t;

typedef struct {
    uint32_t base;
    uint32_t size;
    uint32_t written;
    uint32_t programmed;
    uint32_t crc;
    uint32_t pending_len;
} gd32h77x_upgrade_segment_t;

typedef struct {
    gd32h77x_ota_image_header_t header;
    gd32h77x_ota_union_header_t union_header;
    gd32h77x_ota_patch_header_t patch_header;
    uint32_t package_size;
    uint32_t next_offset;
    uint32_t raw_header_received;
    uint8_t raw_header[GD32H77X_OTA_IMAGE_HEADER_SIZE];
    uint8_t format;
    uint8_t current_slot;
    uint8_t target_slot;
    bool image_ready;
    bool patch_ready;
    bool apply_patch;
    bool validated;
    bool failed;
    gd32h77x_status_t last_error;
    gd32h77x_upgrade_segment_t *pending_segment;
    uint8_t *pending;
    uint32_t write_unit;
    gd32h77x_upgrade_segment_t cnvm;
    gd32h77x_upgrade_segment_t ecnvm;

    uint32_t patch_downloaded;
    uint32_t patch_programmed;
    uint32_t patch_pending_len;
    uint32_t patch_crc;

    uint32_t patch_read_pos;
    uint32_t patch_cache_pos;
    uint32_t patch_cache_len;
    uint32_t patch_record_offset;
    uint32_t patch_record_value;
    uint32_t patch_records_left;
    uint8_t patch_record_kind;
    uint8_t patch_cache[GD32H77X_UPGRADE_PATCH_CACHE_SIZE];
    bool patch_record_loaded;
    bool patch_has_previous;

    uint32_t base_consumed;
    uint32_t base_word_offset;
    uint32_t base_crc;
    uint32_t target_crc;
    uint8_t base_word[4];
    uint8_t base_word_len;
} gd32h77x_upgrade_context_t;

static gd32h77x_upgrade_context_t s_ota;

static uint32_t gd32h77x_upgrade_slot_cnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_BASE
                                       : GD32H77X_PRIMARY_BASE;
}

static uint32_t gd32h77x_upgrade_slot_cnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_SIZE
                                       : GD32H77X_PRIMARY_SIZE;
}

static uint32_t gd32h77x_upgrade_slot_ecnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_BASE
                                       : GD32H77X_ECNVM_CODE_BASE;
}

static uint32_t gd32h77x_upgrade_slot_ecnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_SIZE
                                       : GD32H77X_ECNVM_CODE_SIZE;
}

static uint32_t gd32h77x_upgrade_align_up(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1U) & ~(alignment - 1U);
}

static uint32_t gd32h77x_upgrade_read_u32(const uint8_t *data)
{
    uint32_t value;
    memcpy(&value, data, sizeof(value));
    return value;
}

static void gd32h77x_upgrade_write_u32(uint8_t *data, uint32_t value)
{
    memcpy(data, &value, sizeof(value));
}

static bool gd32h77x_upgrade_layout_id_valid(const char layout_id[48])
{
    const size_t length = strlen(GD32H77X_LAYOUT_ID);
    return length < 48U && memcmp(layout_id, GD32H77X_LAYOUT_ID, length) == 0 &&
           layout_id[length] == '\0';
}

static uint32_t gd32h77x_upgrade_slot_package_limit(void)
{
    return GD32H77X_OTA_IMAGE_HEADER_SIZE +
           gd32h77x_upgrade_align_up(GD32H77X_PRIMARY_SIZE,
                                     GD32H77X_CNVM_ERASE_SIZE) +
           gd32h77x_upgrade_align_up(GD32H77X_ECNVM_CODE_SIZE,
                                     GD32H77X_ECNVM_ERASE_SIZE);
}

static uint32_t gd32h77x_upgrade_package_limit(void)
{
    const uint32_t slot_limit = gd32h77x_upgrade_slot_package_limit();
    if (slot_limit > UINT32_MAX - GD32H77X_SCRATCH_SIZE -
                         GD32H77X_OTA_IMAGE_HEADER_SIZE) {
        return UINT32_MAX;
    }
    return GD32H77X_OTA_IMAGE_HEADER_SIZE + GD32H77X_SCRATCH_SIZE + slot_limit;
}

static gd32h77x_status_t gd32h77x_upgrade_read_metadata(uint32_t index,
                                               gd32h77x_ota_metadata_t *record,
                                               bool *valid)
{
    const uint32_t address = GD32H77X_METADATA_BASE +
                             index * GD32H77X_OTA_SECTOR_SIZE;
    const gd32h77x_status_t status =
        gd32h77x_cnvm_read(address, (uint8_t *)record, sizeof(*record));
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    *valid = gd32h77x_ota_metadata_valid(record) != 0;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_latest_metadata(gd32h77x_ota_metadata_t *record,
                                                 uint32_t *index,
                                                 bool *found)
{
    gd32h77x_ota_metadata_t records[2];
    bool valid[2];
    for (uint32_t i = 0; i < 2U; ++i) {
        const gd32h77x_status_t rt = gd32h77x_upgrade_read_metadata(i, &records[i], &valid[i]);
        if (rt != GD32H77X_STATUS_OK) {
            return rt;
        }
    }
    *found = false;
    memset(record, 0, sizeof(*record));
    *index = 0U;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (valid[i] && (!*found || records[i].sequence > record->sequence)) {
            *record = records[i];
            *index = i;
            *found = true;
        }
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_slot_vector_valid(uint8_t slot, bool *valid)
{
    uint32_t vectors[2];
    const uint32_t base = gd32h77x_upgrade_slot_cnvm_base(slot);
    const uint32_t size = gd32h77x_upgrade_slot_cnvm_size(slot);
    const gd32h77x_status_t status =
        gd32h77x_cnvm_read(base, (uint8_t *)vectors, sizeof(vectors));
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    const uint32_t entry = vectors[1] & ~UINT32_C(1);
    const uint32_t ecnvm_base = gd32h77x_upgrade_slot_ecnvm_base(slot);
    const uint32_t ecnvm_size = gd32h77x_upgrade_slot_ecnvm_size(slot);
    *valid = (vectors[1] & UINT32_C(1)) != 0U &&
             vectors[0] >= GD32H77X_LAYOUT_AXISRAM_BASE &&
             vectors[0] <= GD32H77X_LAYOUT_AXISRAM_BASE + GD32H77X_LAYOUT_AXISRAM_SIZE &&
             ((entry >= base && entry < base + size) ||
              (entry >= ecnvm_base && entry < ecnvm_base + ecnvm_size));
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_current_slot(uint8_t *slot)
{
    gd32h77x_ota_metadata_t record;
    uint32_t index;
    bool found;
    gd32h77x_status_t rt = gd32h77x_upgrade_latest_metadata(&record, &index, &found);
    if (rt != GD32H77X_STATUS_OK) {
        return rt;
    }
    *slot = GD32H77X_OTA_SLOT_A;
    if (!found) {
        return GD32H77X_STATUS_OK;
    }
    *slot = record.active_slot;
    if (record.state == GD32H77X_OTA_STATE_READY &&
        record.pending_slot <= GD32H77X_OTA_SLOT_B) {
        bool valid = false;
        rt = gd32h77x_upgrade_slot_vector_valid(record.pending_slot, &valid);
        if (rt != GD32H77X_STATUS_OK) {
            return rt;
        }
        if (valid) {
            *slot = record.pending_slot;
        }
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_commit_metadata(void)
{
    gd32h77x_ota_metadata_t latest;
    uint32_t latest_index;
    bool found;
    gd32h77x_status_t rt = gd32h77x_upgrade_latest_metadata(&latest, &latest_index, &found);
    if (rt != GD32H77X_STATUS_OK) {
        return rt;
    }

    gd32h77x_ota_metadata_t record;
    memset(&record, 0, sizeof(record));
    record.sequence = found ? latest.sequence + 1U : 1U;
    record.active_slot = s_ota.current_slot;
    record.pending_slot = s_ota.target_slot;
    record.state = GD32H77X_OTA_STATE_READY;
    record.cnvm_size = s_ota.header.cnvm_size;
    record.ecnvm_size = s_ota.header.ecnvm_size;
    record.cnvm_crc32 = s_ota.header.cnvm_crc32;
    record.ecnvm_crc32 = s_ota.header.ecnvm_crc32;
    record.image_version = s_ota.header.image_version;
    gd32h77x_ota_metadata_seal(&record);

    const uint32_t write_index = found ? (latest_index ^ 1U) : 0U;
    const uint32_t address = GD32H77X_METADATA_BASE +
                             write_index * GD32H77X_OTA_SECTOR_SIZE;
    UPG_LOG("metadata commit slot=%u seq=%lu addr=0x%08lx",
            s_ota.target_slot, (unsigned long)record.sequence,
            (unsigned long)address);
    gd32h77x_status_t status = gd32h77x_cnvm_erase(address, GD32H77X_OTA_SECTOR_SIZE);
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("metadata erase failed status=%d", status);
        return status;
    }
    status = gd32h77x_cnvm_program(address, (const uint8_t *)&record, sizeof(record));
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("metadata program failed status=%d", status);
    }
    return status;
}

static gd32h77x_status_t gd32h77x_upgrade_segment_flush(gd32h77x_upgrade_segment_t *segment,
                                               bool padding)
{
    if (segment->pending_len == 0U) {
        return GD32H77X_STATUS_OK;
    }
    const uint32_t actual_len = segment->pending_len;
    segment->crc = gd32h77x_ota_crc32_update(segment->crc, s_ota.pending, actual_len);
    const uint32_t program_len =
        gd32h77x_upgrade_align_up(actual_len, GD32H77X_UPGRADE_PROGRAM_ALIGN);
    if (program_len > actual_len) {
        memset(s_ota.pending + actual_len, 0xFF, program_len - actual_len);
    }

    const bool is_ecnvm = segment->base == GD32H77X_ECNVM_CODE_BASE ||
                          segment->base == GD32H77X_ECNVM_STAGING_BASE;
    const char *name = is_ecnvm ? "ECNVM" : "CNVM";
    UPG_LOG("%s write addr=0x%08lx data=%lu program=%lu%s", name,
            (unsigned long)(segment->base + segment->programmed),
            (unsigned long)actual_len, (unsigned long)program_len,
            padding ? " final" : "");

    for (uint32_t offset = 0U; offset < program_len;
         offset += GD32H77X_UPGRADE_FLASH_CHUNK) {
        uint32_t chunk = program_len - offset;
        if (chunk > GD32H77X_UPGRADE_FLASH_CHUNK) {
            chunk = GD32H77X_UPGRADE_FLASH_CHUNK;
        }
        const gd32h77x_status_t status =
            is_ecnvm
                ? gd32h77x_ecnvm_program(segment->base + segment->programmed + offset,
                                         s_ota.pending + offset, chunk)
                : gd32h77x_cnvm_program(segment->base + segment->programmed + offset,
                                        s_ota.pending + offset, chunk);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
    }
    segment->pending_len = 0U;
    segment->programmed += program_len;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_segment_select(
    gd32h77x_upgrade_segment_t *segment)
{
    if (s_ota.pending_segment == segment) {
        return GD32H77X_STATUS_OK;
    }
    if (s_ota.pending_segment != NULL && s_ota.pending_segment->pending_len != 0U) {
        const gd32h77x_status_t rt =
            gd32h77x_upgrade_segment_flush(s_ota.pending_segment, true);
        if (rt != GD32H77X_STATUS_OK) {
            return rt;
        }
    }
    s_ota.pending_segment = segment;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_segment_feed(gd32h77x_upgrade_segment_t *segment,
                                              const uint8_t *data, uint32_t length)
{
    if (segment->written + length > segment->size) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    gd32h77x_status_t rt = gd32h77x_upgrade_segment_select(segment);
    if (rt != GD32H77X_STATUS_OK) {
        return rt;
    }
    segment->written += length;
    while (length != 0U) {
        if (s_ota.write_unit == 0U || segment->pending_len >= s_ota.write_unit) {
            return GD32H77X_STATUS_NOT_READY;
        }
        const uint32_t room = s_ota.write_unit - segment->pending_len;
        const uint32_t copy = length < room ? length : room;
        memcpy(s_ota.pending + segment->pending_len, data, copy);
        segment->pending_len += copy;
        data += copy;
        length -= copy;
        if (segment->pending_len == s_ota.write_unit) {
            rt = gd32h77x_upgrade_segment_flush(segment, false);
            if (rt != GD32H77X_STATUS_OK) {
                return rt;
            }
        }
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_erase_target(void)
{
    const uint32_t cnvm_base = gd32h77x_upgrade_slot_cnvm_base(s_ota.target_slot);
    const uint32_t ecnvm_base = gd32h77x_upgrade_slot_ecnvm_base(s_ota.target_slot);
    const uint32_t cnvm_erase =
        gd32h77x_upgrade_align_up(s_ota.header.cnvm_size, GD32H77X_CNVM_ERASE_SIZE);
    const uint32_t ecnvm_erase =
        gd32h77x_upgrade_align_up(s_ota.header.ecnvm_size, GD32H77X_ECNVM_ERASE_SIZE);

    UPG_LOG("begin current=%u target=%u cnvm=0x%08lx/%lu ecnvm=0x%08lx/%lu",
            s_ota.current_slot, s_ota.target_slot, (unsigned long)cnvm_base,
            (unsigned long)s_ota.header.cnvm_size, (unsigned long)ecnvm_base,
            (unsigned long)s_ota.header.ecnvm_size);
    UPG_LOG("erase CNVM addr=0x%08lx size=%lu", (unsigned long)cnvm_base,
            (unsigned long)cnvm_erase);
    gd32h77x_status_t status = gd32h77x_cnvm_erase(cnvm_base, cnvm_erase);
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("CNVM erase failed status=%d", status);
        return status;
    }
    UPG_LOG("erase ECNVM addr=0x%08lx size=%lu", (unsigned long)ecnvm_base,
            (unsigned long)ecnvm_erase);
    status = gd32h77x_ecnvm_erase(ecnvm_base, ecnvm_erase);
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("ECNVM erase failed status=%d", status);
        return status;
    }

    s_ota.cnvm = (gd32h77x_upgrade_segment_t){
        .base = cnvm_base,
        .size = s_ota.header.cnvm_size,
        .crc = UINT32_MAX,
    };
    s_ota.ecnvm = (gd32h77x_upgrade_segment_t){
        .base = ecnvm_base,
        .size = s_ota.header.ecnvm_size,
        .crc = UINT32_MAX,
    };
    s_ota.pending_segment = NULL;
    s_ota.image_ready = true;
    UPG_LOG("staging ready");
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_begin_slot_image(void)
{
    if (!gd32h77x_ota_image_header_valid(&s_ota.header) ||
        !gd32h77x_upgrade_layout_id_valid(s_ota.header.layout_id) ||
        s_ota.header.total_size != s_ota.package_size ||
        s_ota.header.target_slot > GD32H77X_OTA_SLOT_B) {
        UPG_LOG("slot header invalid target=%u total=%lu package=%lu layout=%s",
                s_ota.header.target_slot, (unsigned long)s_ota.header.total_size,
                (unsigned long)s_ota.package_size, s_ota.header.layout_id);
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    gd32h77x_status_t rt = gd32h77x_upgrade_current_slot(&s_ota.current_slot);
    if (rt != GD32H77X_STATUS_OK) {
        return rt;
    }
    s_ota.target_slot = (uint8_t)s_ota.header.target_slot;
    if (s_ota.target_slot == s_ota.current_slot ||
        s_ota.header.cnvm_size > gd32h77x_upgrade_slot_cnvm_size(s_ota.target_slot) ||
        s_ota.header.ecnvm_size > gd32h77x_upgrade_slot_ecnvm_size(s_ota.target_slot)) {
        UPG_LOG("slot rejected current=%u target=%u cnvm=%lu ecnvm=%lu",
                s_ota.current_slot, s_ota.target_slot,
                (unsigned long)s_ota.header.cnvm_size,
                (unsigned long)s_ota.header.ecnvm_size);
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return gd32h77x_upgrade_erase_target();
}

static gd32h77x_status_t gd32h77x_upgrade_patch_program_flush(void)
{
    if (s_ota.patch_pending_len == 0U) {
        return GD32H77X_STATUS_OK;
    }
    const uint32_t actual_len = s_ota.patch_pending_len;
    const uint32_t program_len =
        gd32h77x_upgrade_align_up(actual_len, GD32H77X_UPGRADE_PROGRAM_ALIGN);
    if (program_len > actual_len) {
        memset(s_ota.pending + actual_len, 0xFF, program_len - actual_len);
    }
    for (uint32_t offset = 0U; offset < program_len;
         offset += GD32H77X_UPGRADE_FLASH_CHUNK) {
        uint32_t chunk = program_len - offset;
        if (chunk > GD32H77X_UPGRADE_FLASH_CHUNK) {
            chunk = GD32H77X_UPGRADE_FLASH_CHUNK;
        }
        const gd32h77x_status_t status = gd32h77x_cnvm_program(
            GD32H77X_SCRATCH_BASE + s_ota.patch_programmed + offset,
            s_ota.pending + offset, chunk);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
    }
    s_ota.patch_programmed += program_len;
    s_ota.patch_pending_len = 0U;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_patch_feed(const uint8_t *data,
                                              uint32_t length)
{
    if (s_ota.patch_downloaded == 0U) {
        const gd32h77x_status_t status =
            gd32h77x_cnvm_erase(GD32H77X_SCRATCH_BASE, GD32H77X_SCRATCH_SIZE);
        if (status != GD32H77X_STATUS_OK) {
            UPG_LOG("scratch erase failed status=%d", status);
            return status;
        }
        UPG_LOG("scratch erased addr=0x%08lx size=%lu",
                (unsigned long)GD32H77X_SCRATCH_BASE,
                (unsigned long)GD32H77X_SCRATCH_SIZE);
    }
    s_ota.patch_crc = gd32h77x_ota_crc32_update(s_ota.patch_crc, data, length);
    s_ota.patch_downloaded += length;
    while (length != 0U) {
        const uint32_t room = s_ota.write_unit - s_ota.patch_pending_len;
        const uint32_t copy = length < room ? length : room;
        memcpy(s_ota.pending + s_ota.patch_pending_len, data, copy);
        s_ota.patch_pending_len += copy;
        data += copy;
        length -= copy;
        if (s_ota.patch_pending_len == s_ota.write_unit) {
            const gd32h77x_status_t status =
                gd32h77x_upgrade_patch_program_flush();
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
        }
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_patch_read_byte(uint8_t *value)
{
    if (s_ota.patch_read_pos >= s_ota.union_header.patch_size) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (s_ota.patch_read_pos < s_ota.patch_cache_pos ||
        s_ota.patch_read_pos >= s_ota.patch_cache_pos + s_ota.patch_cache_len) {
        s_ota.patch_cache_pos = s_ota.patch_read_pos;
        uint32_t length = s_ota.union_header.patch_size - s_ota.patch_cache_pos;
        if (length > sizeof(s_ota.patch_cache)) {
            length = sizeof(s_ota.patch_cache);
        }
        const gd32h77x_status_t status = gd32h77x_cnvm_read(
            GD32H77X_SCRATCH_BASE + s_ota.patch_cache_pos,
            s_ota.patch_cache, length);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
        s_ota.patch_cache_len = length;
    }
    *value = s_ota.patch_cache[s_ota.patch_read_pos - s_ota.patch_cache_pos];
    s_ota.patch_read_pos++;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_patch_read_u32(uint32_t *value)
{
    uint8_t bytes[4];
    for (uint32_t i = 0U; i < sizeof(bytes); ++i) {
        const gd32h77x_status_t status =
            gd32h77x_upgrade_patch_read_byte(&bytes[i]);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
    }
    *value = gd32h77x_upgrade_read_u32(bytes);
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_patch_record_load(void)
{
    if (s_ota.patch_records_left == 0U) {
        return GD32H77X_STATUS_OK;
    }
    uint32_t gap_words = 0U;
    uint32_t shift = 0U;
    for (uint32_t i = 0U; i < 5U; ++i) {
        uint8_t byte = 0U;
        gd32h77x_status_t status = gd32h77x_upgrade_patch_read_byte(&byte);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
        if (i == 4U && (byte & UINT8_C(0x70)) != 0U) {
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        gap_words |= (uint32_t)(byte & UINT8_C(0x7F)) << shift;
        if ((byte & UINT8_C(0x80)) == 0U) {
            break;
        }
        shift += 7U;
        if (i == 4U) {
            return GD32H77X_STATUS_INVALID_PARAM;
        }
    }
    if (gap_words > (UINT32_MAX - s_ota.patch_record_offset) / 4U) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (s_ota.patch_has_previous && gap_words == 0U) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    const uint32_t offset = s_ota.patch_record_offset + gap_words * 4U;
    if (offset >= s_ota.patch_header.target_size || (offset & 3U) != 0U) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    uint8_t kind = 0U;
    gd32h77x_status_t status = gd32h77x_upgrade_patch_read_byte(&kind);
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    uint32_t value = 0U;
    if (kind == GD32H77X_OTA_PATCH_KIND_EXPLICIT) {
        status = gd32h77x_upgrade_patch_read_u32(&value);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
    } else if (kind != GD32H77X_OTA_PATCH_KIND_ECNVM_DELTA &&
               kind != GD32H77X_OTA_PATCH_KIND_CNVM_DELTA) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    s_ota.patch_record_offset = offset;
    s_ota.patch_record_kind = kind;
    s_ota.patch_record_value = value;
    s_ota.patch_record_loaded = true;
    s_ota.patch_has_previous = true;
    --s_ota.patch_records_left;
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_patch_apply(uint32_t offset,
                                               uint8_t word[4])
{
    if (!s_ota.apply_patch) {
        return GD32H77X_STATUS_OK;
    }
    if (!s_ota.patch_record_loaded) {
        gd32h77x_status_t status = gd32h77x_upgrade_patch_record_load();
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
    }
    if (!s_ota.patch_record_loaded) {
        return GD32H77X_STATUS_OK;
    }
    if (s_ota.patch_record_offset < offset) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (s_ota.patch_record_offset > offset) {
        return GD32H77X_STATUS_OK;
    }

    uint32_t value = gd32h77x_upgrade_read_u32(word);
    if (s_ota.patch_record_kind == GD32H77X_OTA_PATCH_KIND_EXPLICIT) {
        value = s_ota.patch_record_value;
    } else {
        value += s_ota.patch_record_kind == GD32H77X_OTA_PATCH_KIND_ECNVM_DELTA
                     ? s_ota.patch_header.ecnvm_delta
                     : s_ota.patch_header.cnvm_delta;
    }
    gd32h77x_upgrade_write_u32(word, value);
    s_ota.patch_record_loaded = false;

    const gd32h77x_status_t status = gd32h77x_upgrade_patch_record_load();
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    if (s_ota.patch_record_loaded && s_ota.patch_record_offset <= offset) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_target_payload_feed(uint32_t offset,
                                                       const uint8_t *data,
                                                       uint32_t length)
{
    const uint32_t cnvm_start = s_ota.header.cnvm_offset;
    const uint32_t cnvm_end = cnvm_start + s_ota.header.cnvm_size;
    const uint32_t ecnvm_start = s_ota.header.ecnvm_offset;
    const uint32_t ecnvm_end = ecnvm_start + s_ota.header.ecnvm_size;
    while (length != 0U) {
        if (offset >= cnvm_start && offset < cnvm_end) {
            uint32_t copy = cnvm_end - offset;
            if (copy > length) {
                copy = length;
            }
            const gd32h77x_status_t status =
                gd32h77x_upgrade_segment_feed(&s_ota.cnvm, data, copy);
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
            offset += copy;
            data += copy;
            length -= copy;
            continue;
        }
        if (offset >= ecnvm_start && offset < ecnvm_end) {
            uint32_t copy = ecnvm_end - offset;
            if (copy > length) {
                copy = length;
            }
            const gd32h77x_status_t status =
                gd32h77x_upgrade_segment_feed(&s_ota.ecnvm, data, copy);
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
            offset += copy;
            data += copy;
            length -= copy;
            continue;
        }
        uint32_t skip = length;
        if (offset < cnvm_start) {
            const uint32_t gap = cnvm_start - offset;
            if (skip > gap) {
                skip = gap;
            }
        } else if (offset < ecnvm_start) {
            const uint32_t gap = ecnvm_start - offset;
            if (skip > gap) {
                skip = gap;
            }
        } else if (offset < ecnvm_end) {
            const uint32_t gap = ecnvm_end - offset;
            if (skip > gap) {
                skip = gap;
            }
        }
        if (skip == 0U) {
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        offset += skip;
        data += skip;
        length -= skip;
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_begin_union_target(void)
{
    if (!gd32h77x_ota_image_header_valid(&s_ota.header) ||
        !gd32h77x_upgrade_layout_id_valid(s_ota.header.layout_id) ||
        s_ota.header.target_slot != s_ota.target_slot ||
        s_ota.header.total_size > s_ota.patch_header.target_size ||
        s_ota.patch_header.target_size - s_ota.header.total_size >= 4U ||
        s_ota.header.cnvm_size > gd32h77x_upgrade_slot_cnvm_size(s_ota.target_slot) ||
        s_ota.header.ecnvm_size > gd32h77x_upgrade_slot_ecnvm_size(s_ota.target_slot) ||
        (s_ota.header.ecnvm_offset & 3U) != 0U) {
        UPG_LOG("union target header invalid slot=%u total=%lu/%lu cnvm=%lu ecnvm=%lu",
                s_ota.header.target_slot,
                (unsigned long)s_ota.header.total_size,
                (unsigned long)s_ota.patch_header.target_size,
                (unsigned long)s_ota.header.cnvm_size,
                (unsigned long)s_ota.header.ecnvm_size);
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (s_ota.apply_patch &&
        (s_ota.header.cnvm_crc32 != s_ota.patch_header.target_cnvm_crc32 ||
         s_ota.header.ecnvm_crc32 != s_ota.patch_header.target_ecnvm_crc32)) {
        UPG_LOG("union target CRC fields differ from patch table");
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    UPG_LOG("target header slot=%u version=%lu cnvm=%lu ecnvm=%lu",
            s_ota.header.target_slot, (unsigned long)s_ota.header.image_version,
            (unsigned long)s_ota.header.cnvm_size,
            (unsigned long)s_ota.header.ecnvm_size);
    return gd32h77x_upgrade_erase_target();
}

static gd32h77x_status_t gd32h77x_upgrade_target_word_feed(uint32_t offset,
                                                   const uint8_t *base_word)
{
    s_ota.base_crc = gd32h77x_ota_crc32_update(s_ota.base_crc, base_word, 4U);
    uint8_t word[4];
    memcpy(word, base_word, sizeof(word));
    gd32h77x_status_t status = gd32h77x_upgrade_patch_apply(offset, word);
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("patch apply failed offset=%lu status=%d",
                (unsigned long)offset, status);
        return status;
    }
    s_ota.target_crc = gd32h77x_ota_crc32_update(s_ota.target_crc, word, 4U);

    if (offset < GD32H77X_OTA_IMAGE_HEADER_SIZE) {
        memcpy(s_ota.raw_header + offset, word, sizeof(word));
        if (offset + sizeof(word) == GD32H77X_OTA_IMAGE_HEADER_SIZE) {
            memcpy(&s_ota.header, s_ota.raw_header, sizeof(s_ota.header));
            return gd32h77x_upgrade_begin_union_target();
        }
        return GD32H77X_STATUS_OK;
    }
    if (offset >= s_ota.header.total_size) {
        return GD32H77X_STATUS_OK;
    }
    uint32_t logical_length = s_ota.header.total_size - offset;
    if (logical_length > sizeof(word)) {
        logical_length = sizeof(word);
    }
    return gd32h77x_upgrade_target_payload_feed(offset, word, logical_length);
}

static gd32h77x_status_t gd32h77x_upgrade_union_base_feed(const uint8_t *data,
                                                  uint32_t length)
{
    while (length != 0U) {
        if (s_ota.base_word_len == 0U) {
            s_ota.base_word_offset = s_ota.base_consumed;
        }
        s_ota.base_word[s_ota.base_word_len++] = *data++;
        ++s_ota.base_consumed;
        --length;
        if (s_ota.base_word_len == sizeof(s_ota.base_word)) {
            const gd32h77x_status_t status = gd32h77x_upgrade_target_word_feed(
                s_ota.base_word_offset, s_ota.base_word);
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
            s_ota.base_word_len = 0U;
        }
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_finish_union_patch(void)
{
    gd32h77x_status_t status = gd32h77x_upgrade_patch_program_flush();
    if (status != GD32H77X_STATUS_OK) {
        UPG_LOG("patch scratch flush failed status=%d", status);
        return status;
    }
    if (s_ota.patch_downloaded != s_ota.union_header.patch_size) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (~s_ota.patch_crc != s_ota.union_header.patch_crc32) {
        UPG_LOG("patch stream CRC mismatch 0x%08lx/0x%08lx",
                (unsigned long)(~s_ota.patch_crc),
                (unsigned long)s_ota.union_header.patch_crc32);
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    uint32_t flash_crc = UINT32_MAX;
    uint8_t verify[GD32H77X_UPGRADE_PATCH_CACHE_SIZE];
    for (uint32_t offset = 0U; offset < s_ota.union_header.patch_size;) {
        uint32_t length = s_ota.union_header.patch_size - offset;
        if (length > sizeof(verify)) {
            length = sizeof(verify);
        }
        status = gd32h77x_cnvm_read(GD32H77X_SCRATCH_BASE + offset,
                                    verify, length);
        if (status != GD32H77X_STATUS_OK) {
            return status;
        }
        flash_crc = gd32h77x_ota_crc32_update(flash_crc, verify, length);
        offset += length;
    }
    if (~flash_crc != s_ota.union_header.patch_crc32) {
        UPG_LOG("patch scratch CRC mismatch 0x%08lx/0x%08lx",
                (unsigned long)(~flash_crc),
                (unsigned long)s_ota.union_header.patch_crc32);
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    status = gd32h77x_cnvm_read(GD32H77X_SCRATCH_BASE,
                                (uint8_t *)&s_ota.patch_header,
                                sizeof(s_ota.patch_header));
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    if (!gd32h77x_ota_patch_header_valid(&s_ota.patch_header) ||
        s_ota.patch_header.table_size != s_ota.union_header.patch_size ||
        s_ota.patch_header.base_size != s_ota.union_header.base_size ||
        s_ota.patch_header.base_size != s_ota.patch_header.target_size ||
        s_ota.patch_header.base_size > gd32h77x_upgrade_slot_package_limit() ||
        s_ota.patch_header.ecnvm_delta !=
            GD32H77X_ECNVM_STAGING_BASE - GD32H77X_ECNVM_CODE_BASE ||
        s_ota.patch_header.cnvm_delta !=
            GD32H77X_STAGING_BASE - GD32H77X_PRIMARY_BASE) {
        UPG_LOG("patch header invalid table=%lu base=%lu target=%lu",
                (unsigned long)s_ota.patch_header.table_size,
                (unsigned long)s_ota.patch_header.base_size,
                (unsigned long)s_ota.patch_header.target_size);
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    s_ota.patch_read_pos = sizeof(s_ota.patch_header);
    s_ota.patch_cache_pos = 0U;
    s_ota.patch_cache_len = 0U;
    s_ota.patch_record_offset = 0U;
    s_ota.patch_records_left = s_ota.patch_header.record_count;
    s_ota.patch_has_previous = false;
    s_ota.patch_ready = true;
    s_ota.base_crc = UINT32_MAX;
    s_ota.target_crc = UINT32_MAX;
    if (!s_ota.apply_patch) {
        while (s_ota.patch_records_left != 0U) {
            status = gd32h77x_upgrade_patch_record_load();
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
        }
        if (s_ota.patch_read_pos != s_ota.union_header.patch_size) {
            UPG_LOG("patch table has trailing data");
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        s_ota.patch_records_left = s_ota.patch_header.record_count;
        s_ota.patch_read_pos = sizeof(s_ota.patch_header);
        s_ota.patch_cache_pos = 0U;
        s_ota.patch_cache_len = 0U;
        s_ota.patch_record_offset = 0U;
        s_ota.patch_record_loaded = false;
        s_ota.patch_has_previous = false;
    }
    UPG_LOG("patch ready records=%lu size=%lu apply=%u",
            (unsigned long)s_ota.patch_header.record_count,
            (unsigned long)s_ota.union_header.patch_size,
            s_ota.apply_patch ? 1U : 0U);
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_begin_union_package(void)
{
    if (!gd32h77x_ota_union_header_valid(&s_ota.union_header) ||
        !gd32h77x_upgrade_layout_id_valid(s_ota.union_header.layout_id) ||
        s_ota.union_header.total_size != s_ota.package_size ||
        s_ota.union_header.patch_size > GD32H77X_SCRATCH_SIZE ||
        s_ota.union_header.base_size > gd32h77x_upgrade_slot_package_limit()) {
        UPG_LOG("union header invalid total=%lu/%lu patch=%lu base=%lu layout=%s",
                (unsigned long)s_ota.union_header.total_size,
                (unsigned long)s_ota.package_size,
                (unsigned long)s_ota.union_header.patch_size,
                (unsigned long)s_ota.union_header.base_size,
                s_ota.union_header.layout_id);
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    gd32h77x_status_t status = gd32h77x_upgrade_current_slot(&s_ota.current_slot);
    if (status != GD32H77X_STATUS_OK) {
        return status;
    }
    s_ota.target_slot = s_ota.current_slot == GD32H77X_OTA_SLOT_A
                            ? GD32H77X_OTA_SLOT_B
                            : GD32H77X_OTA_SLOT_A;
    s_ota.apply_patch = s_ota.current_slot == GD32H77X_OTA_SLOT_A;
    s_ota.patch_crc = UINT32_MAX;
    UPG_LOG("union begin current=%u target=%u package=%lu patch=%lu base=%lu",
            s_ota.current_slot, s_ota.target_slot,
            (unsigned long)s_ota.package_size,
            (unsigned long)s_ota.union_header.patch_size,
            (unsigned long)s_ota.union_header.base_size);
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_begin_package(void)
{
    const uint32_t magic = gd32h77x_upgrade_read_u32(s_ota.raw_header);
    const uint32_t format = gd32h77x_upgrade_read_u32(s_ota.raw_header + 4U);
    if (magic != GD32H77X_OTA_IMAGE_MAGIC) {
        UPG_LOG("package magic invalid 0x%08lx", (unsigned long)magic);
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (format == GD32H77X_OTA_FORMAT_VERSION) {
        s_ota.format = GD32H77X_UPGRADE_FORMAT_SLOT;
        memcpy(&s_ota.header, s_ota.raw_header, sizeof(s_ota.header));
        UPG_LOG("slot package format v1");
        return gd32h77x_upgrade_begin_slot_image();
    }
    if (format == GD32H77X_OTA_UNION_FORMAT_VERSION) {
        s_ota.format = GD32H77X_UPGRADE_FORMAT_UNION;
        memcpy(&s_ota.union_header, s_ota.raw_header,
               sizeof(s_ota.union_header));
        return gd32h77x_upgrade_begin_union_package();
    }
    UPG_LOG("package format unsupported %lu", (unsigned long)format);
    return GD32H77X_STATUS_UNSUPPORTED;
}

static gd32h77x_status_t gd32h77x_upgrade_process_slot_payload(uint32_t cursor,
                                                       const uint8_t *data,
                                                       uint32_t length)
{
    while (length != 0U) {
        if (cursor >= s_ota.header.cnvm_offset &&
            cursor < s_ota.header.cnvm_offset + s_ota.header.cnvm_size) {
            const uint32_t segment_offset = cursor - s_ota.header.cnvm_offset;
            uint32_t copy = s_ota.header.cnvm_size - segment_offset;
            if (copy > length) {
                copy = length;
            }
            const gd32h77x_status_t rt =
                gd32h77x_upgrade_segment_feed(&s_ota.cnvm, data, copy);
            if (rt != GD32H77X_STATUS_OK) {
                return rt;
            }
            cursor += copy;
            data += copy;
            length -= copy;
            continue;
        }
        if (cursor >= s_ota.header.ecnvm_offset &&
            cursor < s_ota.header.ecnvm_offset + s_ota.header.ecnvm_size) {
            const uint32_t segment_offset = cursor - s_ota.header.ecnvm_offset;
            uint32_t copy = s_ota.header.ecnvm_size - segment_offset;
            if (copy > length) {
                copy = length;
            }
            const gd32h77x_status_t rt =
                gd32h77x_upgrade_segment_feed(&s_ota.ecnvm, data, copy);
            if (rt != GD32H77X_STATUS_OK) {
                return rt;
            }
            cursor += copy;
            data += copy;
            length -= copy;
            continue;
        }
        uint32_t skip = length;
        if (cursor < s_ota.header.cnvm_offset) {
            const uint32_t gap = s_ota.header.cnvm_offset - cursor;
            if (skip > gap) {
                skip = gap;
            }
        } else if (cursor < s_ota.header.ecnvm_offset) {
            const uint32_t gap = s_ota.header.ecnvm_offset - cursor;
            if (skip > gap) {
                skip = gap;
            }
        }
        if (skip == 0U) {
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        cursor += skip;
        data += skip;
        length -= skip;
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_process_union_payload(uint32_t cursor,
                                                        const uint8_t *data,
                                                        uint32_t length)
{
    const uint32_t patch_end =
        s_ota.union_header.patch_offset + s_ota.union_header.patch_size;
    const uint32_t base_start = s_ota.union_header.base_offset;
    const uint32_t base_end = base_start + s_ota.union_header.base_size;
    while (length != 0U) {
        if (cursor < patch_end) {
            if (!s_ota.patch_ready) {
                uint32_t copy = patch_end - cursor;
                if (copy > length) {
                    copy = length;
                }
                const gd32h77x_status_t status =
                    gd32h77x_upgrade_patch_feed(data, copy);
                if (status != GD32H77X_STATUS_OK) {
                    return status;
                }
                cursor += copy;
                data += copy;
                length -= copy;
                if (cursor == patch_end) {
                    const gd32h77x_status_t finish_status =
                        gd32h77x_upgrade_finish_union_patch();
                    if (finish_status != GD32H77X_STATUS_OK) {
                        return finish_status;
                    }
                }
                continue;
            }
        }
        if (cursor < base_start) {
            uint32_t skip = base_start - cursor;
            if (skip > length) {
                skip = length;
            }
            cursor += skip;
            data += skip;
            length -= skip;
            continue;
        }
        if (cursor >= base_start && cursor < base_end) {
            if (!s_ota.patch_ready) {
                return GD32H77X_STATUS_INVALID_PARAM;
            }
            uint32_t copy = base_end - cursor;
            if (copy > length) {
                copy = length;
            }
            const gd32h77x_status_t status =
                gd32h77x_upgrade_union_base_feed(data, copy);
            if (status != GD32H77X_STATUS_OK) {
                return status;
            }
            cursor += copy;
            data += copy;
            length -= copy;
            continue;
        }
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_process_bytes(uint32_t offset,
                                               const uint8_t *data,
                                               uint32_t length)
{
    uint32_t cursor = offset;
    while (length != 0U) {
        if (cursor < GD32H77X_OTA_IMAGE_HEADER_SIZE) {
            const uint32_t header_room = GD32H77X_OTA_IMAGE_HEADER_SIZE - cursor;
            const uint32_t copy = length < header_room ? length : header_room;
            memcpy(s_ota.raw_header + cursor, data, copy);
            s_ota.raw_header_received += copy;
            cursor += copy;
            data += copy;
            length -= copy;
            if (s_ota.raw_header_received == GD32H77X_OTA_IMAGE_HEADER_SIZE) {
                const gd32h77x_status_t rt = gd32h77x_upgrade_begin_package();
                if (rt != GD32H77X_STATUS_OK) {
                    return rt;
                }
            }
            continue;
        }
        if (s_ota.format == GD32H77X_UPGRADE_FORMAT_SLOT) {
            const gd32h77x_status_t rt =
                gd32h77x_upgrade_process_slot_payload(cursor, data, length);
            if (rt != GD32H77X_STATUS_OK) {
                return rt;
            }
            return GD32H77X_STATUS_OK;
        }
        if (s_ota.format == GD32H77X_UPGRADE_FORMAT_UNION) {
            return gd32h77x_upgrade_process_union_payload(cursor, data, length);
        }
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    return GD32H77X_STATUS_OK;
}

static gd32h77x_status_t gd32h77x_upgrade_finalize_image(void)
{
    if (!s_ota.image_ready ||
        s_ota.cnvm.written != s_ota.header.cnvm_size ||
        s_ota.ecnvm.written != s_ota.header.ecnvm_size) {
        UPG_LOG("finalize invalid ready=%u cnvm=%lu/%lu ecnvm=%lu/%lu",
                s_ota.image_ready, (unsigned long)s_ota.cnvm.written,
                (unsigned long)s_ota.header.cnvm_size,
                (unsigned long)s_ota.ecnvm.written,
                (unsigned long)s_ota.header.ecnvm_size);
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    gd32h77x_status_t rt = gd32h77x_upgrade_segment_flush(&s_ota.cnvm, true);
    if (rt != GD32H77X_STATUS_OK) {
        UPG_LOG("CNVM final flush failed status=%d", rt);
        return rt;
    }
    rt = gd32h77x_upgrade_segment_flush(&s_ota.ecnvm, true);
    if (rt != GD32H77X_STATUS_OK) {
        UPG_LOG("ECNVM final flush failed status=%d", rt);
        return rt;
    }

    UPG_LOG("CRC CNVM=0x%08lx/0x%08lx ECNVM=0x%08lx/0x%08lx",
            (unsigned long)(~s_ota.cnvm.crc), (unsigned long)s_ota.header.cnvm_crc32,
            (unsigned long)(~s_ota.ecnvm.crc), (unsigned long)s_ota.header.ecnvm_crc32);
    if (~s_ota.cnvm.crc != s_ota.header.cnvm_crc32 ||
        ~s_ota.ecnvm.crc != s_ota.header.ecnvm_crc32) {
        UPG_LOG("segment CRC validation failed");
        return GD32H77X_STATUS_INVALID_PARAM;
    }

    if (s_ota.format == GD32H77X_UPGRADE_FORMAT_UNION) {
        if (s_ota.base_consumed != s_ota.union_header.base_size ||
            s_ota.base_word_len != 0U ||
            ~s_ota.base_crc != s_ota.union_header.base_crc32) {
            UPG_LOG("base CRC/size validation failed size=%lu/%lu crc=0x%08lx/0x%08lx",
                    (unsigned long)s_ota.base_consumed,
                    (unsigned long)s_ota.union_header.base_size,
                    (unsigned long)(~s_ota.base_crc),
                    (unsigned long)s_ota.union_header.base_crc32);
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        if (s_ota.apply_patch &&
            (~s_ota.target_crc != s_ota.patch_header.target_image_crc32 ||
             s_ota.patch_records_left != 0U || s_ota.patch_record_loaded ||
             s_ota.patch_read_pos != s_ota.union_header.patch_size)) {
            UPG_LOG("target CRC/patch records failed crc=0x%08lx/0x%08lx records=%lu loaded=%u pos=%lu/%lu",
                    (unsigned long)(~s_ota.target_crc),
                    (unsigned long)s_ota.patch_header.target_image_crc32,
                    (unsigned long)s_ota.patch_records_left,
                    s_ota.patch_record_loaded ? 1U : 0U,
                    (unsigned long)s_ota.patch_read_pos,
                    (unsigned long)s_ota.union_header.patch_size);
            return GD32H77X_STATUS_INVALID_PARAM;
        }
        UPG_LOG("union base/target validation OK base=0x%08lx target=0x%08lx",
                (unsigned long)s_ota.union_header.base_crc32,
                s_ota.apply_patch
                    ? (unsigned long)s_ota.patch_header.target_image_crc32
                    : (unsigned long)s_ota.union_header.base_crc32);
    }

    s_ota.validated = true;
    UPG_LOG("last packet validated");
    return GD32H77X_STATUS_OK;
}

static void gd32h77x_upgrade_buffer_release(void)
{
    if (s_ota.pending != NULL) {
        vPortFree(s_ota.pending);
        s_ota.pending = NULL;
    }
    s_ota.write_unit = 0U;
}

#define GD32H77X_UPGRADE_REPAIR_MASK \
    (NVMC_OBREPCTL_EFT_DIEEN | NVMC_OBREPCTL_EFT_PORRSTREPDIS | \
     NVMC_OBREPCTL_EFT_SYSRSTREPDIS)
#define GD32H77X_UPGRADE_REPAIR_SAFE \
    (NVMC_OBREPCTL_EFT_PORRSTREPDIS | NVMC_OBREPCTL_EFT_SYSRSTREPDIS)

gd32h77x_status_t gd32h77x_upgrade_init(void)
{
#if GD32H77X_LAYOUT_CNVM_REPAIR_REQUIRED_DISABLED
    const uint32_t repair = NVMC_OBREPCTL_EFT & GD32H77X_UPGRADE_REPAIR_MASK;
    if (repair != GD32H77X_UPGRADE_REPAIR_SAFE) {
        UPG_LOG("unsafe CNVM repair config OBREPCTL_EFT=0x%08lx; "
                "require PORRSTREPDIS=1 SYSRSTREPDIS=1 DIEEN=0",
                (unsigned long)NVMC_OBREPCTL_EFT);
        return GD32H77X_STATUS_NOT_READY;
    }
    UPG_LOG("CNVM repair disabled; full A/B ECNVM range available");
#else
    UPG_LOG("CNVM repair remains enabled for this layout");
#endif
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_upgrade_get_ability(uint32_t *image_size)
{
    if (image_size == NULL) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    *image_size = gd32h77x_upgrade_package_limit();
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_upgrade_start(uint32_t image_size)
{
    gd32h77x_upgrade_buffer_release();
    memset(&s_ota, 0, sizeof(s_ota));
    if (image_size < GD32H77X_OTA_IMAGE_HEADER_SIZE ||
        image_size > gd32h77x_upgrade_package_limit()) {
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    if (!gd32h77x_cnvm_is_initialized() || !gd32h77x_ecnvm_is_initialized()) {
        return GD32H77X_STATUS_NOT_READY;
    }
#if GD32H77X_LAYOUT_CNVM_REPAIR_REQUIRED_DISABLED
    if ((NVMC_OBREPCTL_EFT & GD32H77X_UPGRADE_REPAIR_MASK) !=
        GD32H77X_UPGRADE_REPAIR_SAFE) {
        UPG_LOG("unsafe CNVM repair config; power-cycle migration required before OTA");
        return GD32H77X_STATUS_NOT_READY;
    }
#endif

    uint32_t write_unit = GD32H77X_UPGRADE_PREFERRED_WRITE_UNIT;
    uint8_t *buffer = pvPortMalloc(write_unit);
    if (buffer == NULL) {
        write_unit = GD32H77X_UPGRADE_FALLBACK_WRITE_UNIT;
        buffer = pvPortMalloc(write_unit);
        UPG_LOG("64KB OTA buffer unavailable; fallback=%lu", (unsigned long)write_unit);
    }
    if (buffer == NULL) {
        UPG_LOG("OTA buffer allocation failed");
        return GD32H77X_STATUS_NOT_READY;
    }
    s_ota.pending = buffer;
    s_ota.write_unit = write_unit;
    s_ota.package_size = image_size;
    UPG_LOG("start package=%lu buffer=%lu", (unsigned long)image_size,
            (unsigned long)write_unit);
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_upgrade_process(uint32_t total_len, uint32_t offset,
                                            const uint8_t *data, uint32_t len,
                                            uint32_t *remain_len)
{
    if (s_ota.failed) {
        return s_ota.last_error;
    }
    if (data == NULL || remain_len == NULL || total_len != s_ota.package_size ||
        offset != s_ota.next_offset || offset > total_len ||
        len > total_len - offset) {
        s_ota.failed = true;
        s_ota.last_error = GD32H77X_STATUS_INVALID_PARAM;
        gd32h77x_upgrade_buffer_release();
        UPG_LOG("data invalid offset=%lu len=%lu next=%lu total=%lu",
                (unsigned long)offset, (unsigned long)len,
                (unsigned long)s_ota.next_offset, (unsigned long)total_len);
        return s_ota.last_error;
    }
    const gd32h77x_status_t rt = gd32h77x_upgrade_process_bytes(offset, data, len);
    if (rt != GD32H77X_STATUS_OK) {
        s_ota.failed = true;
        s_ota.last_error = rt;
        gd32h77x_upgrade_buffer_release();
        UPG_LOG("data failed offset=%lu len=%lu status=%d",
                (unsigned long)offset, (unsigned long)len, rt);
        return rt;
    }
    s_ota.next_offset += len;
    *remain_len = 0U;
    if (s_ota.next_offset == total_len) {
        const gd32h77x_status_t final_rt = gd32h77x_upgrade_finalize_image();
        if (final_rt != GD32H77X_STATUS_OK) {
            s_ota.failed = true;
            s_ota.last_error = final_rt;
            gd32h77x_upgrade_buffer_release();
            return final_rt;
        }
    }
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_upgrade_finish(void)
{
    if (s_ota.failed) {
        const gd32h77x_status_t error = s_ota.last_error;
        gd32h77x_upgrade_buffer_release();
        return error;
    }
    if (!s_ota.validated || s_ota.next_offset != s_ota.package_size) {
        UPG_LOG("finish called before validation: validated=%u next=%lu/%lu",
                s_ota.validated, (unsigned long)s_ota.next_offset,
                (unsigned long)s_ota.package_size);
        gd32h77x_upgrade_buffer_release();
        return GD32H77X_STATUS_INVALID_PARAM;
    }
    gd32h77x_status_t rt = gd32h77x_upgrade_commit_metadata();
    if (rt != GD32H77X_STATUS_OK) {
        UPG_LOG("metadata commit failed status=%d", rt);
        gd32h77x_upgrade_buffer_release();
        return rt;
    }
    gd32h77x_upgrade_buffer_release();
    UPG_LOG("finish OK; reboot required");
    return GD32H77X_STATUS_OK;
}

#else

gd32h77x_status_t gd32h77x_upgrade_init(void)
{
    return GD32H77X_STATUS_OK;
}

gd32h77x_status_t gd32h77x_upgrade_get_ability(uint32_t *image_size)
{
    (void)image_size;
    return GD32H77X_STATUS_UNSUPPORTED;
}

gd32h77x_status_t gd32h77x_upgrade_start(uint32_t image_size)
{
    (void)image_size;
    return GD32H77X_STATUS_UNSUPPORTED;
}

gd32h77x_status_t gd32h77x_upgrade_process(uint32_t total_len, uint32_t offset,
                                            const uint8_t *data, uint32_t len,
                                            uint32_t *remain_len)
{
    (void)total_len;
    (void)offset;
    (void)data;
    (void)len;
    (void)remain_len;
    return GD32H77X_STATUS_UNSUPPORTED;
}

gd32h77x_status_t gd32h77x_upgrade_finish(void)
{
    return GD32H77X_STATUS_UNSUPPORTED;
}

#endif
