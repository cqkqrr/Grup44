/*
 * deadlock.h - Kilitlenme tespiti, izleme ve kurtarma
 *
 * Yöntem: belirli aralıklarla sistemin anlık görüntüsü alınır ve Kaynak
 * Tahsis Grafiği "indirgenir". İlerleyebilen işçiler ve onların serbest
 * bırakabileceği kaynakları bekleyenler elenir; geriye kalan işçiler asla
 * ilerleyemez. Kalanlar arasında Bekleme Grafiği'nde (wait-for graph)
 * döngü aranır.
 */
#ifndef DEADLOCK_H
#define DEADLOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "types.h"

/* Bir işçinin analiz için kopyalanmış durumu. */
typedef struct {
    worker_state_t state;
    int wait_buf; /* Beklenen tampon veya NO_BUFFER */
    int in, out;  /* İşçinin girdi/çıktı tamponu    */
    uint64_t wait_seq;
    double wait_since;
    int abort_count;
} worker_snap_t;

typedef struct {
    int worker_count, buffer_count;
    worker_snap_t workers[MAX_WORKERS];
    int lock_owner[MAX_BUFFERS];
} snapshot_t;

/* Bir döngüde en az iki işçi vardır; ayrık döngü sayısı bunu aşamaz. */
#define MAX_CYCLES (MAX_WORKERS / 2)

/* Tek bir kilitlenme. */
typedef struct {
    int workers[MAX_WORKERS];   /* workers[i], workers[i+1]'i bekler        */
    int len;
    bool affected[MAX_WORKERS]; /* Döngü dışında olup onu bekleyen işçiler  */
} cycle_t;

/* Analiz sonucu. */
typedef struct {
    bool stuck[MAX_WORKERS]; /* Asla ilerleyemeyecek işçiler               */
    int stuck_count;
    cycle_t cycles[MAX_CYCLES]; /* Birbirinden bağımsız kilitlenmeler      */
    int cycle_count;            /* 0 ise döngüsel bekleme yok              */
} analysis_t;

/* Yan etkisi olmayan saf analiz fonksiyonu (birim testleri bunu çağırır). */
void deadlock_analyze(const snapshot_t *s, analysis_t *out);

/* İzleyicinin topladığı istatistikler. */
typedef struct {
    int64_t deadlocks;          /* Tespit edilen kilitlenme sayısı            */
    int64_t recoveries;         /* Kurban seçilerek çözülenler                */
    double detect_latency_ms;   /* Oluşma -> tespit süreleri toplamı          */
    double detect_latency_max;
    double first_at_ms;         /* İlk kilitlenmenin başlangıca göre zamanı   */
    int64_t scans;
    int64_t contention_events;  /* Bir kilitte 2+ işçinin beklediği durumlar  */
    int max_lock_waiters;
    int64_t long_blocks;        /* Uzun süre bloke kalan bekleme sayısı       */
} monitor_stats_t;

/* İzleyici iş parçacığını başlatır / bitirip istatistikleri verir. */
bool monitor_start(system_t *sys, long period_ms, bool recover);
void monitor_join(monitor_stats_t *out);

#endif
