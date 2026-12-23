/*
 * sync.c - İzlenen mutex ve semafor işlemleri
 *
 * Bekleme düzeni her kaynakta aynıdır:
 *   1) Önce beklemeden dene (trylock / trywait). Başarılıysa iş biter.
 *   2) Olmadıysa "bekliyor" durumunu kaydet ve zaman aşımlı bekle.
 *      Kaynak serbest kalırsa işletim sistemi işçiyi hemen uyandırır;
 *      zaman aşımı yalnızca durdurma/kurtarma isteğini denetlemek içindir.
 */
#include "sync.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/logger.h"
#include "common/utils.h"

/* Durdurma ve kurtarma isteklerinin en geç fark edilme süresi. */
#define WAIT_SLICE_MS 20

static pthread_mutex_t g_monitor = PTHREAD_MUTEX_INITIALIZER;

void monitor_lock(void) { pthread_mutex_lock(&g_monitor); }
void monitor_unlock(void) { pthread_mutex_unlock(&g_monitor); }

/* Senkronizasyon çağrısının beklenmedik hatası veri bütünlüğünü bozar;
 * devam etmek yerine açık bir mesajla sonlanılır. */
static void fatal(const char *what, int err)
{
    fprintf(stderr, "ÖLÜMCÜL HATA: %s: %s\n", what, strerror(err));
    abort();
}

/* Beklemenin başladığını kaydeder. */
static void begin_wait(worker_t *w, worker_state_t state, buffer_t *b)
{
    monitor_lock();
    w->state = state;
    w->wait_buf = b;
    w->wait_since = now_ms();
    w->wait_seq++;
    atomic_store(&w->abort_requested, false);
    monitor_unlock();
}

/* Beklemenin bittiğini kaydeder. Kilit alındıysa sahiplik aynı anda yazılır;
 * böylece izleyici tutarsız bir ara durum görmez. */
static void end_wait(worker_t *w, buffer_t *acquired_lock)
{
    monitor_lock();
    w->state = STATE_RUNNING;
    w->wait_buf = NULL;
    if (acquired_lock)
        acquired_lock->owner = w->index;
    monitor_unlock();
}

/* Zaman aşımı sonrası: beklemeyi kesmek gerekiyor mu? */
static wait_result_t check_interrupt(worker_t *w)
{
    if (stop_requested())
        return WAIT_STOPPED;
    if (atomic_load(&w->abort_requested))
        return WAIT_ABORTED;
    return WAIT_OK;
}

/* Bloke olma istatistiğini günceller. */
static void record_block(worker_t *w, double waited)
{
    w->stats.block_count++;
    if (waited > w->stats.block_max_ms)
        w->stats.block_max_ms = waited;
}

wait_result_t sync_lock(worker_t *w, buffer_t *b)
{
    wait_result_t result = WAIT_OK;
    bool contended = false;
    double start = now_ms();

    int rc = pthread_mutex_trylock(&b->mutex);
    if (rc == EBUSY) {
        contended = true;
        begin_wait(w, STATE_WAIT_LOCK, b);
        log_event(LOG_SYNC, "İş parçacığı %s, %s kilidini bekliyor", w->name, b->name);
        for (;;) {
            struct timespec deadline;
            deadline_after_ms(&deadline, WAIT_SLICE_MS);
            rc = pthread_mutex_timedlock(&b->mutex, &deadline);
            if (rc == 0)
                break;
            if (rc != ETIMEDOUT)
                fatal("pthread_mutex_timedlock", rc);
            result = check_interrupt(w);
            if (result != WAIT_OK)
                break;
        }
    } else if (rc != 0) {
        fatal("pthread_mutex_trylock", rc);
    }

    end_wait(w, result == WAIT_OK ? b : NULL);
    double waited = now_ms() - start;
    w->stats.lock_ops++;
    w->stats.lock_wait_ms += waited;
    if (contended)
        record_block(w, waited);
    if (result != WAIT_OK)
        return result;

    /* Kritik bölgeye girildi. Karşılıklı dışlama gerçekten sağlanıyorsa
     * içerideki işçi sayısı bu noktada 0 olmalıdır. */
    if (atomic_fetch_add(&b->inside, 1) != 0)
        atomic_fetch_add(&b->violations, 1);
    b->acquisitions++;
    b->lock_wait_ms += waited;
    if (contended)
        b->contended++;
    log_event(LOG_SYNC, "İş parçacığı %s, %s kilidini aldı", w->name, b->name);
    return WAIT_OK;
}

void sync_unlock(worker_t *w, buffer_t *b)
{
    /* Log, kilit bırakılmadan önce yazılır; aksi halde sonraki sahibin
     * "aldı" satırı "bıraktı" satırının önüne geçebilirdi. */
    log_event(LOG_SYNC, "İş parçacığı %s, %s kilidini bıraktı", w->name, b->name);
    atomic_fetch_sub(&b->inside, 1);
    monitor_lock();
    b->owner = NO_OWNER;
    monitor_unlock();
    int rc = pthread_mutex_unlock(&b->mutex);
    if (rc != 0)
        fatal("pthread_mutex_unlock", rc);
}

/* İki semafor için ortak bekleme. */
static wait_result_t wait_semaphore(worker_t *w, buffer_t *b, sem_t *sem,
                                    worker_state_t state, const char *reason)
{
    wait_result_t result = WAIT_OK;
    bool blocked = false;
    double start = now_ms();

    if (sem_trywait(sem) != 0) {
        if (errno != EAGAIN && errno != EINTR)
            fatal("sem_trywait", errno);
        blocked = true;
        begin_wait(w, state, b);
        log_event(LOG_SYNC, "İş parçacığı %s bekliyor: %s tamponu %s", w->name, b->name, reason);
        for (;;) {
            struct timespec deadline;
            deadline_after_ms(&deadline, WAIT_SLICE_MS);
            if (sem_timedwait(sem, &deadline) == 0)
                break;
            if (errno == EINTR)
                continue;
            if (errno != ETIMEDOUT)
                fatal("sem_timedwait", errno);
            result = check_interrupt(w);
            if (result != WAIT_OK)
                break;
        }
        end_wait(w, NULL);
    }

    double waited = now_ms() - start;
    w->stats.sem_ops++;
    w->stats.sem_wait_ms += waited;
    if (blocked)
        record_block(w, waited);
    return result;
}

wait_result_t sync_wait_slot(worker_t *w, buffer_t *b)
{
    return wait_semaphore(w, b, &b->slots, STATE_WAIT_SLOT, "dolu");
}

wait_result_t sync_wait_item(worker_t *w, buffer_t *b)
{
    return wait_semaphore(w, b, &b->items, STATE_WAIT_ITEM, "boş");
}

void sync_post_slot(buffer_t *b)
{
    if (sem_post(&b->slots) != 0)
        fatal("sem_post", errno);
}

void sync_post_item(buffer_t *b)
{
    if (sem_post(&b->items) != 0)
        fatal("sem_post", errno);
}

void sync_worker_done(worker_t *w)
{
    monitor_lock();
    w->state = STATE_DONE;
    w->wait_buf = NULL;
    monitor_unlock();
}
