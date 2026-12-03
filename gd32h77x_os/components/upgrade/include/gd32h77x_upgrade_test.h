/**
 * @file gd32h77x_upgrade_test.h
 * @brief Local hardware test helpers for GD32H77X ping-pong OTA.
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */
#ifndef GD32H77X_UPGRADE_TEST_H
#define GD32H77X_UPGRADE_TEST_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t current_slot;
    uint8_t active_slot;
    uint8_t pending_slot;
    uint8_t state;
    uint32_t sequence;
    bool metadata_valid;
    bool slot_a_valid;
    bool slot_b_valid;
} gd32h77x_upgrade_test_status_t;

int gd32h77x_upgrade_test_get_status(gd32h77x_upgrade_test_status_t *status);
int gd32h77x_upgrade_test_select_slot(uint8_t slot);
int gd32h77x_upgrade_test_invalidate_slot(uint8_t slot);
int gd32h77x_upgrade_test_clear_metadata(void);

#endif /* GD32H77X_UPGRADE_TEST_H */
