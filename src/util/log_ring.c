/**
 * @file log_ring.c
 * @brief Implémentation du tampon circulaire de logs (fournie, infra).
 *
 * Invariants (sous `lock`) :
 *  - 0 <= count <= capacity ;
 *  - la plus ancienne entrée est à l'indice `head` ;
 *  - la prochaine écriture se fait à (head + count) % capacity.
 */
#include "util/log_ring.h"

#include <pthread.h>
#include <stdlib.h>

struct log_ring {
    pthread_mutex_t lock;
    log_ring_entry_t *entries;
    size_t capacity;
    size_t head;
    size_t count;
    uint64_t dropped;
};

log_ring_t *log_ring_create(size_t capacity)
{
    if (capacity == 0) {
        return NULL;
    }
    log_ring_t *ring = calloc(1, sizeof *ring);
    if (ring == NULL) {
        return NULL;
    }
    ring->entries = calloc(capacity, sizeof *ring->entries);
    if (ring->entries == NULL || pthread_mutex_init(&ring->lock, NULL) != 0) {
        free(ring->entries);
        free(ring);
        return NULL;
    }
    ring->capacity = capacity;
    return ring;
}

void log_ring_destroy(log_ring_t *ring)
{
    if (ring == NULL) {
        return;
    }
    pthread_mutex_destroy(&ring->lock);
    free(ring->entries);
    free(ring);
}

void log_ring_push(log_ring_t *ring, log_level_t level, const char *text)
{
    if (ring == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&ring->lock);
    size_t idx;
    if (ring->count == ring->capacity) {
        /* Plein : on écrase la plus ancienne, la tête avance. */
        idx = ring->head;
        ring->head = (ring->head + 1) % ring->capacity;
        ring->dropped++;
    } else {
        idx = (ring->head + ring->count) % ring->capacity;
        ring->count++;
    }
    ring->entries[idx].level = level;
    pq_strlcpy(ring->entries[idx].text, sizeof ring->entries[idx].text, text);
    (void)pthread_mutex_unlock(&ring->lock);
}

size_t log_ring_drain(log_ring_t *ring, log_ring_entry_t *out, size_t max)
{
    if (ring == NULL || out == NULL || max == 0) {
        return 0;
    }
    (void)pthread_mutex_lock(&ring->lock);
    size_t n = PQ_MIN(max, ring->count);
    for (size_t i = 0; i < n; ++i) {
        out[i] = ring->entries[ring->head];
        ring->head = (ring->head + 1) % ring->capacity;
    }
    ring->count -= n;
    (void)pthread_mutex_unlock(&ring->lock);
    return n;
}

size_t log_ring_size(log_ring_t *ring)
{
    if (ring == NULL) {
        return 0;
    }
    (void)pthread_mutex_lock(&ring->lock);
    size_t n = ring->count;
    (void)pthread_mutex_unlock(&ring->lock);
    return n;
}

uint64_t log_ring_dropped(log_ring_t *ring)
{
    if (ring == NULL) {
        return 0;
    }
    (void)pthread_mutex_lock(&ring->lock);
    uint64_t d = ring->dropped;
    (void)pthread_mutex_unlock(&ring->lock);
    return d;
}

void log_ring_sink(const log_record_t *record, void *user_data)
{
    if (record == NULL || user_data == NULL) {
        return;
    }
    char line[LOG_LINE_MAX];
    log_format_record(record, line, sizeof line);
    log_ring_push((log_ring_t *)user_data, record->level, line);
}
