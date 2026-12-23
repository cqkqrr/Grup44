/*
 * sync.h - İzlenen (tracked) senkronizasyon işlemleri
 *
 * pthread mutex ve POSIX semaforlarının üzerine ince bir katmandır.
 * Eklediği şeyler:
 *   - kim neyi bekliyor / kim neyi tutuyor bilgisinin kaydı (kilitlenme analizi)
 *   - bekleme sürelerinin ölçülmesi
 *   - beklemenin durdurma veya kurtarma isteğiyle kesilebilmesi
 */
#ifndef SYNC_H
#define SYNC_H

#include "types.h"

typedef enum {
    WAIT_OK,      /* Kaynak alındı                                   */
    WAIT_STOPPED, /* Program kapanıyor, kaynak ALINMADI              */
    WAIT_ABORTED  /* Kilitlenmeyi çözmek için vazgeçildi, ALINMADI   */
} wait_result_t;

/* İzleme verilerini koruyan genel kilit. deadlock.c anlık görüntü alırken
 * de bunu kullanır. Bu kilit tutulurken başka hiçbir kilit alınmaz. */
void monitor_lock(void);
void monitor_unlock(void);

/* Tampon mutex'i. */
wait_result_t sync_lock(worker_t *w, buffer_t *b);
void sync_unlock(worker_t *w, buffer_t *b);

/* Semaforlar: boş yer (üretici) ve dolu yer (tüketici). */
wait_result_t sync_wait_slot(worker_t *w, buffer_t *b);
wait_result_t sync_wait_item(worker_t *w, buffer_t *b);
void sync_post_slot(buffer_t *b);
void sync_post_item(buffer_t *b);

/* İşçi sonlanırken durumunu günceller. */
void sync_worker_done(worker_t *w);

#endif
