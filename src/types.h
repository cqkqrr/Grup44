/*
 * types.h - Modüllerin paylaştığı temel veri yapıları
 */
#ifndef TYPES_H
#define TYPES_H

#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define MAX_NAME 32
#define MAX_BUFFERS 16
#define MAX_WORKERS 64
#define NO_OWNER (-1)
#define NO_BUFFER (-1)

/* Tamponlarda taşınan öğe. */
typedef struct {
    int64_t value;     /* Üretilen tamsayı                                 */
    double entered_at; /* Tampona giriş anı (tamponda kalma süresi için)   */
} item_t;

/* Sınırlı tampon: dairesel dizi + bir mutex + iki sayan semafor. */
typedef struct {
    int index;
    char name[MAX_NAME];

    /* --- mutex ile korunan alanlar --- */
    item_t *data;
    int capacity;
    int head;  /* Sıradaki çıkarılacak konum */
    int tail;  /* Sıradaki eklenecek konum   */
    int count; /* Mevcut öğe sayısı          */

    pthread_mutex_t mutex; /* Kritik bölge kilidi                         */
    sem_t slots;           /* Boş yer sayısı: üretici bunda bekler        */
    sem_t items;           /* Dolu yer sayısı: tüketici bunda bekler      */

    int owner; /* Kilidin sahibi olan işçi; izleme kilidiyle korunur       */

    /* --- karşılıklı dışlama denetimi --- */
    atomic_int inside;     /* Kritik bölgedeki işçi sayısı (en fazla 1 olmalı) */
    atomic_int violations; /* Saptanan ihlal sayısı (0 olmalı)                 */

    /* --- istatistikler (mutex tutulurken güncellenir) --- */
    int64_t acquisitions; /* Kilidin toplam alınma sayısı     */
    int64_t contended;    /* Beklemek zorunda kalınan alımlar */
    double lock_wait_ms;  /* Kilitte toplam bekleme           */
    double residency_ms;  /* Öğelerin tamponda toplam kalışı  */
    int64_t removals;
    int max_count;        /* Görülen en yüksek doluluk        */
} buffer_t;

typedef enum { WORKER_PRODUCER, WORKER_CONSUMER } worker_type_t;

/* İşçinin izleme sistemi tarafından görülen durumu. */
typedef enum {
    STATE_RUNNING,   /* Çalışıyor veya uyuyor: kendiliğinden ilerler */
    STATE_WAIT_LOCK, /* Bir tamponun mutex'ini bekliyor              */
    STATE_WAIT_SLOT, /* Tampon dolu: boş yer bekliyor                */
    STATE_WAIT_ITEM, /* Tampon boş: öğe bekliyor                     */
    STATE_DONE       /* Sonlandı                                     */
} worker_state_t;

/* Yalnızca sahibi olan iş parçacığı yazar; ana program join sonrası okur.
 * Bu nedenle ayrıca kilit gerektirmez. */
typedef struct {
    int64_t produced, produced_sum;       /* Sisteme yeni giren öğeler    */
    int64_t removed;                      /* Tampondan alınan öğeler      */
    int64_t finished, finished_sum;       /* Sistemden çıkan öğeler       */
    int64_t transferred;                  /* Başka tampona aktarılanlar   */
    int64_t dropped, dropped_sum;         /* Kurtarma/kapanışta bırakılan */
    int64_t lock_ops, sem_ops;            /* Kilit ve semafor istekleri   */
    double lock_wait_ms, sem_wait_ms;     /* Bu isteklerde geçen süre     */
    int64_t block_count;                  /* Kaç kez bloke olundu         */
    double block_max_ms;                  /* En uzun tek bloke süresi     */
    int64_t aborts;                       /* Kaç kez kurban seçildi       */
} worker_stats_t;

typedef struct {
    int index;
    char name[MAX_NAME];
    worker_type_t type;
    buffer_t *in;    /* Tüketilen tampon (üreticide NULL)                 */
    buffer_t *out;   /* Üretilen tampon (yalnız tüketen işçide NULL)      */
    long period_ms;  /* Üretim aralığı veya işleme süresi                 */
    bool nested;     /* İç içe kilitleme kipi (kilitlenme deneyi)         */
    long hold_ms;    /* İç içe kipte ilk kilit alındıktan sonraki bekleme */
    pthread_t thread;

    /* --- izleme kilidiyle korunan alanlar --- */
    worker_state_t state;
    buffer_t *wait_buf;
    double wait_since;
    uint64_t wait_seq; /* Her yeni beklemede artar; eski/yeni ayrımı sağlar */
    int abort_count;   /* Kurban seçiminde adalet için                      */

    atomic_bool abort_requested; /* Kilitlenmeyi çözmek için "vazgeç" isteği */
    worker_stats_t stats;
} worker_t;

/* Tüm sistem. */
typedef struct {
    buffer_t buffers[MAX_BUFFERS];
    int buffer_count;
    worker_t workers[MAX_WORKERS];
    int worker_count;
} system_t;

#endif
