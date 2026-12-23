/*
 * producer.c - Üretici: belirli aralıklarla tamsayı üretip tampona ekler
 */
#include "producer.h"

#include "buffer.h"
#include "common/logger.h"
#include "common/utils.h"
#include "sync.h"

/* Her üreticinin sayıları ayrı bir aralıktan gelir (1. üretici 1000001,
 * 1000002, ...). Böylece logda bir öğenin kaynağı değerinden anlaşılır. */
#define VALUE_BASE 1000000LL

void *producer_main(void *arg)
{
    worker_t *w = arg;
    int64_t next = (w->index + 1) * VALUE_BASE + 1;

    log_event(LOG_SYSTEM, "Üretici %s başladı: %s tamponuna her %ld ms'de bir", w->name,
              w->out->name, w->period_ms);
    while (!stop_requested()) {
        sleep_ms(w->period_ms); /* Üretim süresi */
        if (stop_requested())
            break;

        wait_result_t r = buffer_insert(w, w->out, next);
        if (r == WAIT_STOPPED)
            break;
        if (r == WAIT_ABORTED) {
            w->stats.aborts++; /* Aynı değer sonraki turda yeniden denenir */
            continue;
        }
        w->stats.produced++;
        w->stats.produced_sum += next;
        next++;
    }
    sync_worker_done(w);
    return NULL;
}
