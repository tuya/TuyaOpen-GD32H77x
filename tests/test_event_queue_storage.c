#include "at_event_queue.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

static uint8_t storage[AT_EVENT_STORAGE_BYTES] __attribute__((aligned(AT_EVENT_STORAGE_ALIGNMENT)));

int main(void)
{
    at_event_queue_t queue;
    memset(storage, 0xcc, sizeof(storage));
    at_event_queue_init(&queue);
    assert(!at_event_queue_attach_storage(&queue, NULL, AT_EVENT_STORAGE_BYTES));
    assert(!at_event_queue_attach_storage(&queue, storage, AT_EVENT_STORAGE_BYTES - 1U));
    assert(!at_event_queue_attach_storage(&queue, storage + 1U, AT_EVENT_STORAGE_BYTES));
    assert(at_event_queue_attach_storage(&queue, storage, AT_EVENT_STORAGE_BYTES));

    uint8_t *data = at_event_queue_data_acquire(&queue);
    assert(data != NULL && data >= storage && data < storage + AT_EVENT_DATA_BYTES);
    assert(at_event_queue_slot_for_data(&queue, data) == 0U);
    uint8_t pattern[AT_EVENT_DATA_SLOT_SIZE];
    memset(pattern, 0x5a, sizeof(pattern));
    const size_t partial_length = AT_EVENT_DATA_SLOT_SIZE - 5U;
    at_event_queue_copy_to_storage(data, pattern, partial_length);
    at_event_queue_data_release(&queue, 0U);
    assert(at_event_queue_data(&queue, 0U) == data);
    uint8_t copied[AT_EVENT_DATA_SLOT_SIZE];
    at_event_queue_copy_from_storage(copied, data, sizeof(copied));
    assert(!memcmp(copied, pattern, partial_length));
    for (size_t index = partial_length; index < sizeof(copied); ++index) {
        assert(copied[index] == 0xccU);
    }

    data = at_event_queue_data_acquire(&queue);
    assert(data == at_event_queue_data(&queue, 0U));
    at_event_queue_copy_to_storage(data, pattern, sizeof(pattern));
    at_event_queue_data_release(&queue, 0U);
    at_event_queue_copy_from_storage(copied, data, sizeof(copied));
    assert(!memcmp(copied, pattern, sizeof(pattern)));

    char *line = at_event_queue_line_acquire(&queue);
    assert(line != NULL && line >= (char *)(storage + AT_EVENT_DATA_BYTES));
    assert(at_event_queue_slot_for_line(&queue, line) == 0U);
    at_event_queue_copy_to_storage(line, "OK", 2U);
    assert(at_event_queue_line(&queue, 0U) == line);
    char copied_line[4] = {0};
    at_event_queue_copy_from_storage(copied_line, line, sizeof(copied_line));
    assert(memcmp(copied_line, "OK", 2U) == 0);
    assert((unsigned char)copied_line[2] == 0xccU);
    assert((unsigned char)copied_line[3] == 0xccU);
    at_event_queue_line_release(&queue, 0U);

    for (unsigned i = 0U; i < AT_EVENT_DATA_SLOTS; ++i) {
        assert(at_event_queue_data_acquire(&queue) != NULL);
    }
    assert(at_event_queue_data_acquire(&queue) == NULL);
    for (unsigned i = 0U; i < AT_EVENT_DATA_SLOTS; ++i) {
        at_event_queue_data_release(&queue, (uint8_t)i);
    }
    assert(at_event_queue_data_acquire(&queue) != NULL);

    for (unsigned i = 0U; i < AT_EVENT_LINE_SLOTS; ++i) {
        assert(at_event_queue_line_acquire(&queue) != NULL);
    }
    assert(at_event_queue_line_acquire(&queue) == NULL);
    for (unsigned i = 0U; i < AT_EVENT_LINE_SLOTS; ++i) {
        at_event_queue_line_release(&queue, (uint8_t)i);
    }
    assert(at_event_queue_line_acquire(&queue) != NULL);

    return 0;
}
