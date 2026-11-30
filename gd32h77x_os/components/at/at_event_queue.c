/**
 * @file at_event_queue.c
 * @brief Bounded SPSC event queue with fixed binary-data slots.
 */
#include "at_event_queue.h"

#include <string.h>

static uint32_t load_acquire(const volatile uint32_t *value)
{
    return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

static void store_release(volatile uint32_t *destination, uint32_t value)
{
    __atomic_store_n(destination, value, __ATOMIC_RELEASE);
}

static uint8_t *data_base(at_event_queue_t *queue)
{
#if defined(GD32H77X_AT_QUEUE_PSRAM) && (GD32H77X_AT_QUEUE_PSRAM == 1)
    return queue->data;
#else
    return &queue->data[0][0];
#endif
}

static char *line_base(at_event_queue_t *queue)
{
#if defined(GD32H77X_AT_QUEUE_PSRAM) && (GD32H77X_AT_QUEUE_PSRAM == 1)
    return queue->lines;
#else
    return &queue->lines[0][0];
#endif
}

void at_event_queue_init(at_event_queue_t *queue)
{
    if (!queue) {
        return;
    }
    memset(queue, 0, sizeof(*queue));
    queue->next_sequence = 1U;
}

#if defined(GD32H77X_AT_QUEUE_PSRAM) && (GD32H77X_AT_QUEUE_PSRAM == 1)
bool at_event_queue_attach_storage(at_event_queue_t *queue, void *storage, size_t size)
{
    if (!queue || !storage || size < AT_EVENT_STORAGE_BYTES ||
        ((uintptr_t)storage % AT_EVENT_STORAGE_ALIGNMENT) != 0U) {
        return false;
    }
    queue->data = storage;
    queue->lines = (char *)queue->data + AT_EVENT_DATA_BYTES;
    return true;
}
#endif

void at_event_queue_copy_to_storage(void *destination, const void *source, size_t length)
{
#if defined(GD32H77X_AT_QUEUE_PSRAM) && (GD32H77X_AT_QUEUE_PSRAM == 1)
    /* The mapped APS6408L path only supports aligned 32-bit operations.
     * Keep even partial head/tail accesses as 32-bit read-modify-writes. */
    uintptr_t address = (uintptr_t)destination;
    const uint8_t *src = source;
    const size_t head = address & (sizeof(uint32_t) - 1U);
    if (head != 0U && length != 0U) {
        uint8_t *word_address = (uint8_t *)(address - head);
        uint32_t word = *(volatile const uint32_t *)word_address;
        size_t count = sizeof(word) - head;
        if (count > length) {
            count = length;
        }
        memcpy((uint8_t *)&word + head, src, count);
        *(volatile uint32_t *)word_address = word;
        address += count;
        src += count;
        length -= count;
    }
    while (length >= sizeof(uint32_t)) {
        uint32_t word;
        memcpy(&word, src, sizeof(word));
        *(volatile uint32_t *)address = word;
        address += sizeof(word);
        src += sizeof(word);
        length -= sizeof(word);
    }
    if (length != 0U) {
        uint32_t word = *(volatile const uint32_t *)address;
        memcpy(&word, src, length);
        *(volatile uint32_t *)address = word;
    }
    /* Complete the posted mapped writes before publishing the queue entry to
     * the consumer task through a semaphore. */
#if defined(__arm__)
    __asm volatile("dsb sy" ::: "memory");
#endif
#else
    memcpy(destination, source, length);
#endif
}

void at_event_queue_copy_from_storage(void *destination, const void *source, size_t length)
{
#if defined(GD32H77X_AT_QUEUE_PSRAM) && (GD32H77X_AT_QUEUE_PSRAM == 1)
    /* Never use byte loads from mapped PSRAM: only aligned 32-bit loads are
     * valid on this board. */
    uint8_t *dst = destination;
    uintptr_t address = (uintptr_t)source;
    const size_t head = address & (sizeof(uint32_t) - 1U);
    if (head != 0U && length != 0U) {
        const uint32_t word =
            *(volatile const uint32_t *)(address - head);
        size_t count = sizeof(word) - head;
        if (count > length) {
            count = length;
        }
        memcpy(dst, (const uint8_t *)&word + head, count);
        address += count;
        dst += count;
        length -= count;
    }
    while (length >= sizeof(uint32_t)) {
        const uint32_t word = *(volatile const uint32_t *)address;
        memcpy(dst, &word, sizeof(word));
        address += sizeof(word);
        dst += sizeof(word);
        length -= sizeof(word);
    }
    if (length != 0U) {
        const uint32_t word = *(volatile const uint32_t *)address;
        memcpy(dst, &word, length);
    }
#if defined(__arm__)
    __asm volatile("dsb sy" ::: "memory");
#endif
#else
    memcpy(destination, source, length);
#endif
}

uint32_t at_event_queue_pending(const at_event_queue_t *queue)
{
    if (!queue) {
        return 0U;
    }
    const uint32_t write = load_acquire(&queue->write_index);
    const uint32_t read = load_acquire(&queue->read_index);
    return write - read;
}

bool at_event_queue_enqueue(at_event_queue_t *queue, const at_queued_event_t *event)
{
    if (!queue || !event) {
        return false;
    }
    const uint32_t write = queue->write_index;
    const uint32_t read = load_acquire(&queue->read_index);
    if ((uint32_t)(write - read) >= AT_EVENT_QUEUE_DEPTH) {
        return false;
    }
    at_queued_event_t queued = *event;
    queued.sequence = queue->next_sequence++;
    queue->events[write & (AT_EVENT_QUEUE_DEPTH - 1U)] = queued;
    store_release(&queue->write_index, write + 1U);
    const uint32_t pending = write + 1U - read;
    if (pending > queue->event_queue_high_water) {
        queue->event_queue_high_water = pending;
    }
    return true;
}

bool at_event_queue_dequeue(at_event_queue_t *queue, at_queued_event_t *event)
{
    if (!queue || !event) {
        return false;
    }
    const uint32_t read = queue->read_index;
    const uint32_t write = load_acquire(&queue->write_index);
    if (read == write) {
        return false;
    }
    *event = queue->events[read & (AT_EVENT_QUEUE_DEPTH - 1U)];
    store_release(&queue->read_index, read + 1U);
    return true;
}

uint8_t *at_event_queue_data_acquire(at_event_queue_t *queue)
{
    if (!queue) {
        return NULL;
    }
    uint32_t expected = load_acquire(&queue->data_slot_used);
    for (;;) {
        const uint32_t available = (~expected) & ((UINT32_C(1) << AT_EVENT_DATA_SLOTS) - 1U);
        if (!available) {
            ++queue->data_slot_exhausted;
            return NULL;
        }
        const uint8_t slot = (uint8_t)__builtin_ctz(available);
        if (__atomic_compare_exchange_n(&queue->data_slot_used, &expected, expected | (UINT32_C(1) << slot),
                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            const uint32_t used = (uint32_t)__builtin_popcount(expected | (UINT32_C(1) << slot));
            if (used > queue->data_slot_high_water) {
                queue->data_slot_high_water = used;
            }
            return data_base(queue) + (size_t)slot * AT_EVENT_DATA_SLOT_SIZE;
        }
    }
}

char *at_event_queue_line_acquire(at_event_queue_t *queue)
{
    if (!queue) {
        return NULL;
    }
    uint32_t expected = load_acquire(&queue->line_slot_used);
    for (;;) {
        const uint32_t available = (~expected) & ((UINT32_C(1) << AT_EVENT_LINE_SLOTS) - 1U);
        if (!available) {
            ++queue->line_slot_exhausted;
            return NULL;
        }
        const uint8_t slot = (uint8_t)__builtin_ctz(available);
        if (__atomic_compare_exchange_n(&queue->line_slot_used, &expected, expected | (UINT32_C(1) << slot),
                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            const uint32_t used = (uint32_t)__builtin_popcount(expected | (UINT32_C(1) << slot));
            if (used > queue->line_slot_high_water) {
                queue->line_slot_high_water = used;
            }
            return line_base(queue) + (size_t)slot * AT_EVENT_LINE_SLOT_SIZE;
        }
    }
}

void at_event_queue_line_release(at_event_queue_t *queue, uint8_t slot)
{
    if (!queue || slot >= AT_EVENT_LINE_SLOTS) {
        return;
    }
    (void)__atomic_fetch_and(&queue->line_slot_used, ~(UINT32_C(1) << slot), __ATOMIC_RELEASE);
}

char *at_event_queue_line(at_event_queue_t *queue, uint8_t slot)
{
    if (!queue || slot >= AT_EVENT_LINE_SLOTS) {
        return NULL;
    }
    return line_base(queue) + (size_t)slot * AT_EVENT_LINE_SLOT_SIZE;
}

uint8_t at_event_queue_slot_for_line(at_event_queue_t *queue, const char *line)
{
    const uintptr_t begin = queue ? (uintptr_t)line_base(queue) : 0U;
    const uintptr_t value = (uintptr_t)line;
    if (!queue || !line || value < begin || value >= begin + AT_EVENT_LINE_BYTES) {
        return AT_EVENT_LINE_SLOT_NONE;
    }
    const size_t offset = (size_t)(value - begin);
    return (uint8_t)(offset / AT_EVENT_LINE_SLOT_SIZE);
}

void at_event_queue_data_release(at_event_queue_t *queue, uint8_t slot)
{
    if (!queue || slot >= AT_EVENT_DATA_SLOTS) {
        return;
    }
    (void)__atomic_fetch_and(&queue->data_slot_used, ~(UINT32_C(1) << slot), __ATOMIC_RELEASE);
}

uint8_t *at_event_queue_data(at_event_queue_t *queue, uint8_t slot)
{
    if (!queue || slot >= AT_EVENT_DATA_SLOTS) {
        return NULL;
    }
    return data_base(queue) + (size_t)slot * AT_EVENT_DATA_SLOT_SIZE;
}

uint8_t at_event_queue_slot_for_data(at_event_queue_t *queue, const uint8_t *data)
{
    const uintptr_t begin = queue ? (uintptr_t)data_base(queue) : 0U;
    const uintptr_t value = (uintptr_t)data;
    if (!queue || !data || value < begin || value >= begin + AT_EVENT_DATA_BYTES) {
        return AT_EVENT_DATA_SLOT_NONE;
    }
    const size_t offset = (size_t)(value - begin);
    return (uint8_t)(offset / AT_EVENT_DATA_SLOT_SIZE);
}

void at_event_queue_get_stats(const at_event_queue_t *queue, at_event_queue_stats_t *stats)
{
    if (!stats) {
        return;
    }
    memset(stats, 0, sizeof(*stats));
    if (!queue) {
        return;
    }
    stats->event_queue_high_water = queue->event_queue_high_water;
    stats->data_slot_high_water = queue->data_slot_high_water;
    stats->data_slot_exhausted = queue->data_slot_exhausted;
    stats->line_slot_high_water = queue->line_slot_high_water;
    stats->line_slot_exhausted = queue->line_slot_exhausted;
}
