/*
 * consumer.c - Tüketici: tampondan öğe alır, işler, gerekirse başka
 * tampona ekler
 *
 * Üç çalışma biçimi vardır:
 *   A>C1            yalnızca tüketir
 *   B>C3>A, safe    girdi kilidini bırakır, işler, sonra çıktıya ekler
 *   B>C3>A, nested  iki kilidi birden tutar (kilitlenme deneyi)
 */
#include "consumer.h"

#include "buffer.h"
#include "common/logger.h"
#include "common/utils.h"
#include "sync.h"

/* Elde kalan bir öğenin sistemden bırakıldığını kaydeder. */
static void drop_item(worker_t *w, int64_t value)
{
    w->stats.dropped++;
    w->stats.dropped_sum += value;
}

/* Yalnızca tüketen işçinin bir turu. */
static wait_result_t consume_once(worker_t *w)
{
    int64_t value;
    wait_result_t r = buffer_remove(w, w->in, &value);
    if (r != WAIT_OK)
        return r;
    w->stats.removed++;
    w->stats.finished++;
    w->stats.finished_sum += value;
    sleep_ms(w->period_ms); /* Hesaplamayı temsil eder */
    return WAIT_OK;
}

/* Güvenli aktarım: aynı anda en fazla BİR kilit tutulur, bu yüzden kilitler
 * arasında döngüsel bekleme oluşamaz. */
static wait_result_t transfer_safe_once(worker_t *w)
{
    int64_t value;
    wait_result_t r = buffer_remove(w, w->in, &value);
    if (r != WAIT_OK)
        return r;
    w->stats.removed++;
    sleep_ms(w->period_ms);

    r = buffer_insert(w, w->out, value + 1); /* İşlenmiş değer: +1 */
    if (r != WAIT_OK) {
        /* Kapanış veya kurtarma: öğe tampona dönemez, kaydı tutulup bırakılır. */
        drop_item(w, value);
        return r;
    }
    w->stats.transferred++;
    return WAIT_OK;
}

/* İç içe kilitli aktarım: kilitlenmeye açıktır. */
static wait_result_t transfer_nested_once(worker_t *w)
{
    int64_t value;
    wait_result_t r = buffer_transfer_nested(w, &value);
    if (r != WAIT_OK)
        return r;
    w->stats.removed++;
    w->stats.transferred++;
    sleep_ms(w->period_ms);
    return WAIT_OK;
}

void *consumer_main(void *arg)
{
    worker_t *w = arg;
    wait_result_t (*step)(worker_t *) = consume_once;
    if (w->out)
        step = w->nested ? transfer_nested_once : transfer_safe_once;

    log_event(LOG_SYSTEM, "Tüketici %s başladı: %s tamponundan okur%s%s, işleme süresi %ld ms",
              w->name, w->in->name, w->out ? ", çıktı tamponu " : "", w->out ? w->out->name : "",
              w->period_ms);
    while (!stop_requested()) {
        wait_result_t r = step(w);
        if (r == WAIT_STOPPED)
            break;
        if (r == WAIT_ABORTED) {
            w->stats.aborts++;
            log_event(LOG_MONITOR, "%s kurban seçildi: tuttuğu kaynakları bıraktı", w->name);
            sleep_ms(w->period_ms); /* Diğer işçilere ilerleme fırsatı ver */
        }
    }
    sync_worker_done(w);
    return NULL;
}
