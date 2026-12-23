/*
 * buffer.h - Sınırlı tampon (bounded buffer)
 */
#ifndef BUFFER_H
#define BUFFER_H

#include <stdbool.h>

#include "sync.h"
#include "types.h"

bool buffer_init(buffer_t *b, int index, const char *name, int capacity);
void buffer_destroy(buffer_t *b);

/* Dolu/boş kontrolleri. Tamponun kilidi tutulurken çağrılmalıdır. */
bool buffer_is_full(const buffer_t *b);
bool buffer_is_empty(const buffer_t *b);

/* Öğe ekler; tampon doluysa yer açılana kadar bekler. */
wait_result_t buffer_insert(worker_t *w, buffer_t *b, int64_t value);

/* Öğe çıkarır; tampon boşsa öğe gelene kadar bekler. */
wait_result_t buffer_remove(worker_t *w, buffer_t *b, int64_t *value);

/* Bir öğeyi w->in tamponundan w->out tamponuna İÇ İÇE kilitleyerek taşır:
 * girdi kilidi bırakılmadan çıktı kilidi istenir. Zıt yönde çalışan iki işçi
 * kilitleri zıt sırada alacağından kilitlenme oluşabilir (Deney 3).
 * Sonuç WAIT_OK değilse tüm adımlar geri alınmıştır, öğe yerindedir. */
wait_result_t buffer_transfer_nested(worker_t *w, int64_t *value);

#endif
