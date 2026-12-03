/**
 * @file gd32h77x_ota_boot.c
 * @brief Minimal ping-pong boot selector executing from the protected boot slot.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#include "gd32h77x_upgrade.h"
#include "gd32h77x_memory_layout.h"

#if defined(GD32H77X_UPGRADE_ENABLED)

#include "gd32h77x_78x.h"

#define GD32H77X_BOOTLOADER_TEXT __attribute__((section(".bootloader.text"), used))
#define GD32H77X_OTA_METADATA_RECORD_OFFSET(index) \
    ((uint32_t)GD32H77X_METADATA_BASE + (uint32_t)(index) * GD32H77X_OTA_SECTOR_SIZE)

static GD32H77X_BOOTLOADER_TEXT uint32_t gd32h77x_ota_slot_cnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_BASE
                                       : GD32H77X_PRIMARY_BASE;
}

static GD32H77X_BOOTLOADER_TEXT uint32_t gd32h77x_ota_slot_cnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_STAGING_SIZE
                                       : GD32H77X_PRIMARY_SIZE;
}

static GD32H77X_BOOTLOADER_TEXT uint32_t gd32h77x_ota_slot_ecnvm_base(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_BASE
                                       : GD32H77X_ECNVM_CODE_BASE;
}

static GD32H77X_BOOTLOADER_TEXT uint32_t gd32h77x_ota_slot_ecnvm_size(uint8_t slot)
{
    return slot == GD32H77X_OTA_SLOT_B ? GD32H77X_ECNVM_STAGING_SIZE
                                       : GD32H77X_ECNVM_CODE_SIZE;
}

static GD32H77X_BOOTLOADER_TEXT int gd32h77x_ota_valid_ram(uint32_t address,
                                                            uint32_t size)
{
    const uint64_t axis_start = GD32H77X_LAYOUT_AXISRAM_BASE;
    const uint64_t axis_end = axis_start + GD32H77X_LAYOUT_AXISRAM_SIZE;
    const uint64_t dtcm_start = UINT64_C(0x20000000);
    const uint64_t dtcm_end = UINT64_C(0x20040000);
    if (size == 0U) {
        return 0;
    }
    (void)size;
    /* ARM uses an initial MSP one byte past the RAM window, so accept the
     * inclusive end for the vector-fetched stack pointer. */
    return (address >= axis_start && address <= axis_end) ||
           (address >= dtcm_start && address <= dtcm_end);
}

static GD32H77X_BOOTLOADER_TEXT int gd32h77x_ota_slot_image_valid(uint8_t slot)
{
    const uint32_t base = gd32h77x_ota_slot_cnvm_base(slot);
    const uint32_t size = gd32h77x_ota_slot_cnvm_size(slot);
    const uint32_t stack = *(const volatile uint32_t *)(uintptr_t)base;
    const uint32_t entry = *(const volatile uint32_t *)(uintptr_t)(base + 4U);
    const uint32_t entry_address = entry & ~UINT32_C(1);
    const uint32_t ecnvm_base = gd32h77x_ota_slot_ecnvm_base(slot);
    const uint32_t ecnvm_size = gd32h77x_ota_slot_ecnvm_size(slot);
    if ((entry & UINT32_C(1)) == 0U || !gd32h77x_ota_valid_ram(stack, 8U)) {
        return 0;
    }
    return (entry_address >= base && entry_address < base + size) ||
           (entry_address >= ecnvm_base && entry_address < ecnvm_base + ecnvm_size);
}

static GD32H77X_BOOTLOADER_TEXT const gd32h77x_ota_metadata_t *
gd32h77x_ota_valid_record(uint32_t address)
{
    const gd32h77x_ota_metadata_t *record =
        (const gd32h77x_ota_metadata_t *)(uintptr_t)address;
    return gd32h77x_ota_metadata_valid(record) ? record : NULL;
}

static GD32H77X_BOOTLOADER_TEXT uint8_t gd32h77x_ota_select_slot(void)
{
    const gd32h77x_ota_metadata_t *record_a =
        gd32h77x_ota_valid_record(GD32H77X_OTA_METADATA_RECORD_OFFSET(0));
    const gd32h77x_ota_metadata_t *record_b =
        gd32h77x_ota_valid_record(GD32H77X_OTA_METADATA_RECORD_OFFSET(1));
    const gd32h77x_ota_metadata_t *record = record_a;
    if (record_b != NULL && (record_a == NULL || record_b->sequence > record_a->sequence)) {
        record = record_b;
    }

    uint8_t active = GD32H77X_OTA_SLOT_A;
    uint8_t pending = GD32H77X_OTA_SLOT_NONE;
    if (record != NULL) {
        active = record->active_slot;
        if (record->state == GD32H77X_OTA_STATE_READY) {
            pending = record->pending_slot;
        }
    }

    if (pending <= GD32H77X_OTA_SLOT_B && gd32h77x_ota_slot_image_valid(pending)) {
        return pending;
    }
    if (gd32h77x_ota_slot_image_valid(active)) {
        return active;
    }
    const uint8_t alternate = active == GD32H77X_OTA_SLOT_A
                                  ? GD32H77X_OTA_SLOT_B
                                  : GD32H77X_OTA_SLOT_A;
    return gd32h77x_ota_slot_image_valid(alternate) ? alternate : GD32H77X_OTA_SLOT_NONE;
}

__attribute__((noreturn, section(".bootloader.text"), used))
void gd32h77x_upgrade_boot_entry(void)
{
    __disable_irq();
    __DSB();
    __ISB();

    const uint8_t slot = gd32h77x_ota_select_slot();
    if (slot <= GD32H77X_OTA_SLOT_B) {
        const uint32_t vector_base = gd32h77x_ota_slot_cnvm_base(slot);
        const uint32_t stack = *(const volatile uint32_t *)(uintptr_t)vector_base;
        const uint32_t entry = *(const volatile uint32_t *)(uintptr_t)(vector_base + 4U);
        SCB->VTOR = vector_base;
        __DSB();
        __ISB();
        __asm volatile("msr msp, %0\n"
                       "dsb\n"
                       "isb\n"
                       "bx %1\n"
                       :
                       : "r"(stack), "r"(entry)
                       : "memory");
    }

    for (;;) {
        __asm volatile("wfi");
    }
}

#endif /* GD32H77X_UPGRADE_ENABLED */
