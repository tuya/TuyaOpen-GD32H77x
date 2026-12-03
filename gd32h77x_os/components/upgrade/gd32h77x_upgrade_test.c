/**
 * @file gd32h77x_upgrade_test.c
 * @brief Local hardware test helpers for GD32H77X ping-pong OTA.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#include "gd32h77x_upgrade_test.h"

#if defined(GD32H77X_UPGRADE_ENABLED)

#include "gd32h77x_cnvm.h"
#include "gd32h77x_memory_layout.h"
#include "gd32h77x_upgrade.h"

#include <string.h>

static uint32_t slot_cnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_BASE
                                       : GD32H77X_PRIMARY_BASE;
}

static uint32_t slot_cnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_SIZE
                                       : GD32H77X_PRIMARY_SIZE;
}

static uint32_t slot_ecnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_BASE
                                       : GD32H77X_ECNVM_CODE_BASE;
}

static uint32_t slot_ecnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_SIZE
                                       : GD32H77X_ECNVM_CODE_SIZE;
}

static bool slot_vector_valid(uint8_t slot)
{
    uint32_t vectors[2];
    if (slot > GD32H77X_OTA_SLOT_B) {
        return false;
    }
    const uint32_t base = slot_cnvm_base(slot);
    const uint32_t size = slot_cnvm_size(slot);
    if (gd32h77x_cnvm_read(base, (uint8_t *)vectors, sizeof(vectors)) !=
        GD32H77X_STATUS_OK) {
        return false;
    }
    const uint32_t entry = vectors[1] & ~UINT32_C(1);
    const uint32_t ecnvm_base = slot_ecnvm_base(slot);
    const uint32_t ecnvm_size = slot_ecnvm_size(slot);
    return (vectors[1] & UINT32_C(1)) != 0U &&
           vectors[0] >= GD32H77X_LAYOUT_AXISRAM_BASE &&
           vectors[0] <= GD32H77X_LAYOUT_AXISRAM_BASE +
                             GD32H77X_LAYOUT_AXISRAM_SIZE &&
           ((entry >= base && entry < base + size) ||
            (entry >= ecnvm_base && entry < ecnvm_base + ecnvm_size));
}

static int latest_metadata(gd32h77x_ota_metadata_t *record,
                           uint32_t *index, bool *found)
{
    gd32h77x_ota_metadata_t records[2] = {0};
    bool valid[2] = {false, false};
    for (uint32_t i = 0U; i < 2U; ++i) {
        const uint32_t address = GD32H77X_METADATA_BASE +
                                 i * GD32H77X_OTA_SECTOR_SIZE;
        if (gd32h77x_cnvm_read(address, (uint8_t *)&records[i],
                               sizeof(records[i])) != GD32H77X_STATUS_OK) {
            return -1;
        }
        valid[i] = gd32h77x_ota_metadata_valid(&records[i]) != 0;
    }

    *found = false;
    *index = 0U;
    memset(record, 0, sizeof(*record));
    for (uint32_t i = 0U; i < 2U; ++i) {
        if (valid[i] && (!*found || records[i].sequence > record->sequence)) {
            *record = records[i];
            *index = i;
            *found = true;
        }
    }
    return 0;
}

static uint8_t current_slot(void)
{
    gd32h77x_ota_metadata_t record;
    uint32_t index;
    bool found;
    if (latest_metadata(&record, &index, &found) != 0 || !found) {
        return GD32H77X_OTA_SLOT_A;
    }
    if (record.state == GD32H77X_OTA_STATE_READY &&
        record.pending_slot <= GD32H77X_OTA_SLOT_B &&
        slot_vector_valid(record.pending_slot)) {
        return record.pending_slot;
    }
    return record.active_slot;
}

static int write_metadata(uint8_t active_slot, uint8_t pending_slot)
{
    gd32h77x_ota_metadata_t latest;
    uint32_t latest_index;
    bool found;
    if (latest_metadata(&latest, &latest_index, &found) != 0) {
        return -1;
    }

    gd32h77x_ota_metadata_t record;
    memset(&record, 0, sizeof(record));
    record.sequence = found ? latest.sequence + 1U : 1U;
    record.active_slot = active_slot;
    record.pending_slot = pending_slot;
    record.state = pending_slot <= GD32H77X_OTA_SLOT_B
                       ? GD32H77X_OTA_STATE_READY
                       : GD32H77X_OTA_STATE_IDLE;
    gd32h77x_ota_metadata_seal(&record);

    const uint32_t write_index = found ? (latest_index ^ 1U) : 0U;
    const uint32_t address = GD32H77X_METADATA_BASE +
                             write_index * GD32H77X_OTA_SECTOR_SIZE;
    if (gd32h77x_cnvm_erase(address, GD32H77X_OTA_SECTOR_SIZE) !=
        GD32H77X_STATUS_OK) {
        return -1;
    }
    return gd32h77x_cnvm_program(address, (const uint8_t *)&record,
                                 sizeof(record)) == GD32H77X_STATUS_OK ? 0 : -1;
}

int gd32h77x_upgrade_test_get_status(gd32h77x_upgrade_test_status_t *status)
{
    if (status == NULL) {
        return -1;
    }
    gd32h77x_ota_metadata_t record;
    uint32_t index;
    bool found;
    if (latest_metadata(&record, &index, &found) != 0) {
        return -1;
    }
    memset(status, 0, sizeof(*status));
    status->current_slot = current_slot();
    status->metadata_valid = found;
    status->slot_a_valid = slot_vector_valid(GD32H77X_OTA_SLOT_A);
    status->slot_b_valid = slot_vector_valid(GD32H77X_OTA_SLOT_B);
    if (found) {
        status->active_slot = record.active_slot;
        status->pending_slot = record.pending_slot;
        status->state = record.state;
        status->sequence = record.sequence;
    } else {
        status->active_slot = GD32H77X_OTA_SLOT_A;
        status->pending_slot = GD32H77X_OTA_SLOT_NONE;
    }
    return 0;
}

int gd32h77x_upgrade_test_select_slot(uint8_t slot)
{
    const uint8_t active = current_slot();
    if (slot > GD32H77X_OTA_SLOT_B || slot == active ||
        !slot_vector_valid(slot)) {
        return -1;
    }
    return write_metadata(active, slot);
}

int gd32h77x_upgrade_test_invalidate_slot(uint8_t slot)
{
    const uint8_t active = current_slot();
    if (slot > GD32H77X_OTA_SLOT_B || slot == active) {
        return -1;
    }
    if (gd32h77x_cnvm_erase(slot_cnvm_base(slot), GD32H77X_CNVM_ERASE_SIZE) !=
        GD32H77X_STATUS_OK) {
        return -1;
    }
    return write_metadata(active, slot);
}

int gd32h77x_upgrade_test_clear_metadata(void)
{
    return gd32h77x_cnvm_erase(GD32H77X_METADATA_BASE,
                               2U * GD32H77X_OTA_SECTOR_SIZE) ==
                   GD32H77X_STATUS_OK
               ? 0
               : -1;
}

#else

int gd32h77x_upgrade_test_get_status(gd32h77x_upgrade_test_status_t *status)
{
    (void)status;
    return -1;
}

int gd32h77x_upgrade_test_select_slot(uint8_t slot)
{
    (void)slot;
    return -1;
}

int gd32h77x_upgrade_test_invalidate_slot(uint8_t slot)
{
    (void)slot;
    return -1;
}

int gd32h77x_upgrade_test_clear_metadata(void)
{
    return -1;
}

#endif
