/*
 * buffer.c - Sınırlı tamponun gerçekleştirimi
 *
 * Klasik çözüm kullanılır: "slots" boş yerleri, "items" dolu yerleri sayar;
 * mutex ise dizinin kendisini korur. Semafor HER ZAMAN mutex'ten önce
 * beklenir. Ters sırada, dolu tamponda bekleyen üretici kilidi elinde tutar
 * ve tüketicinin yer açmasını engellerdi.
 */
#include "buffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/logger.h"
#include "common/utils.h"

bool buffer_init(buffer_t *b, int index, const char *name, int capacity)
{
    memset(b, 0, sizeof *b);
    b->index = index;
    snprintf(b->name, sizeof b->name, "%s", name);
    b->capacity = capacity;
    b->owner = NO_OWNER;
    b->data = calloc((size_t)capacity, sizeof *b->data);
    if (!b->data)
        return false;
    if (pthread_mutex_init(&b->mutex, NULL) != 0)
        goto fail_data;
    if (sem_init(&b->slots, 0, (unsigned)capacity) != 0)
        goto fail_mutex;
    if (sem_init(&b->items, 0, 0) != 0)
        goto fail_slots;
    return true;

fail_slots:
    sem_destroy(&b->slots);
fail_mutex:
    pthread_mutex_destroy(&b->mutex);
fail_data:
    free(b->data);
    b->data = NULL;
    return false;
}

void buffer_destroy(buffer_t *b)
{
    sem_destroy(&b->items);
    sem_destroy(&b->slots);
    pthread_mutex_destroy(&b->mutex);
    free(b->data);
    b->data = NULL;
}

bool buffer_is_full(const buffer_t *b) { return b->count == b->capacity; }
bool buffer_is_empty(const buffer_t *b) { return b->count == 0; }

/* Dairesel diziye ekleme. Kilit tutulurken çağrılır. */
static void push_locked(buffer_t *b, int64_t value)
{
    if (buffer_is_full(b)) { /* Semafor doğruysa buraya hiç gelinmez */
        atomic_fetch_add(&b->violations, 1);
        return;
    }
    b->data[b->tail] = (item_t){ .value = value, .entered_at = now_ms() };
    b->tail = (b->tail + 1) % b->capacity;
    b->count++;
    if (b->count > b->max_count)
        b->max_count = b->count;
}

/* Dairesel diziden çıkarma. Kilit tutulurken çağrılır. */
static int64_t pop_locked(buffer_t *b)
{
    if (buffer_is_empty(b)) { /* Semafor doğruysa buraya hiç gelinmez */
        atomic_fetch_add(&b->violations, 1);
        return 0;
    }
    item_t it = b->data[b->head];
    b->head = (b->head + 1) % b->capacity;
    b->count--;
    b->removals++;
    b->residency_ms += now_ms() - it.entered_at;
    return it.value;
}

wait_result_t buffer_insert(worker_t *w, buffer_t *b, int64_t value)
{
    wait_result_t r = sync_wait_slot(w, b);
    if (r != WAIT_OK)
        return r;
    r = sync_lock(w, b);
    if (r != WAIT_OK) {
        sync_post_slot(b); /* Ayrılan yeri geri ver */
        return r;
    }
    push_locked(b, value);
    log_event(LOG_PRODUCE, "%s, %s tamponuna %lld ekledi (doluluk %d/%d)", w->name, b->name,
              (long long)value, b->count, b->capacity);
    sync_unlock(w, b);
    sync_post_item(b);
    return WAIT_OK;
}

wait_result_t buffer_remove(worker_t *w, buffer_t *b, int64_t *value)
{
    wait_result_t r = sync_wait_item(w, b);
    if (r != WAIT_OK)
        return r;
    r = sync_lock(w, b);
    if (r != WAIT_OK) {
        sync_post_item(b); /* Ayrılan öğeyi geri ver */
        return r;
    }
    *value = pop_locked(b);
    log_event(LOG_CONSUME, "%s, %s tamponundan %lld aldı (doluluk %d/%d)", w->name, b->name,
              (long long)*value, b->count, b->capacity);
    sync_unlock(w, b);
    sync_post_slot(b);
    return WAIT_OK;
}

wait_result_t buffer_transfer_nested(worker_t *w, int64_t *value)
{
    buffer_t *src = w->in, *dst = w->out;

    wait_result_t r = sync_wait_item(w, src);
    if (r != WAIT_OK)
        return r;
    r = sync_lock(w, src); /* 1. kilit */
    if (r != WAIT_OK)
        goto undo_item;

    /* İlk kilit eldeyken geçen süre, zıt sıradaki işçinin de kendi ilk
     * kilidini alma olasılığını artırır. */
    sleep_ms(w->hold_ms);

    r = sync_wait_slot(w, dst); /* Tut ve bekle (hold and wait) */
    if (r != WAIT_OK)
        goto undo_src;
    r = sync_lock(w, dst); /* 2. kilit: döngüsel bekleme burada oluşur */
    if (r != WAIT_OK)
        goto undo_slot;

    *value = pop_locked(src);
    log_event(LOG_CONSUME, "%s, %s tamponundan %lld aldı (doluluk %d/%d)", w->name, src->name,
              (long long)*value, src->count, src->capacity);
    push_locked(dst, *value + 1); /* İşlenmiş değer: +1 */
    log_event(LOG_PRODUCE, "%s, %s tamponuna %lld ekledi (doluluk %d/%d)", w->name, dst->name,
              (long long)*value + 1, dst->count, dst->capacity);

    sync_unlock(w, dst);
    sync_unlock(w, src);
    sync_post_item(dst);
    sync_post_slot(src);
    return WAIT_OK;

    /* Geri alma: kaynaklar alındıkları sıranın tersine bırakılır. */
undo_slot:
    sync_post_slot(dst);
undo_src:
    sync_unlock(w, src);
undo_item:
    sync_post_item(src);
    return r;
}
