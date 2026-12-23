/*
 * metrics.c - Performans metrikleri ve senkronizasyon doğrulaması
 */
#include "metrics.h"

#include <stdio.h>

#include "common/logger.h"

/* Tüm işçilerin toplamları. */
typedef struct {
    worker_stats_t sum;
    double producer_blocked_ms, consumer_blocked_ms;
    int producers, consumers;
    int64_t remaining, remaining_sum; /* Bitişte tamponlarda kalan öğeler */
    int64_t acquisitions, contended, removals;
    double residency_ms;
    int violations;
} totals_t;

static double ratio(double a, double b) { return b > 0.0 ? a / b : 0.0; }

static double blocked_ms(const worker_stats_t *s) { return s->lock_wait_ms + s->sem_wait_ms; }

static totals_t collect(const system_t *sys)
{
    totals_t t = { 0 };
    for (int i = 0; i < sys->worker_count; i++) {
        const worker_t *w = &sys->workers[i];
        const worker_stats_t *s = &w->stats;
        t.sum.produced += s->produced;
        t.sum.produced_sum += s->produced_sum;
        t.sum.removed += s->removed;
        t.sum.finished += s->finished;
        t.sum.finished_sum += s->finished_sum;
        t.sum.transferred += s->transferred;
        t.sum.dropped += s->dropped;
        t.sum.dropped_sum += s->dropped_sum;
        t.sum.lock_ops += s->lock_ops;
        t.sum.sem_ops += s->sem_ops;
        t.sum.lock_wait_ms += s->lock_wait_ms;
        t.sum.sem_wait_ms += s->sem_wait_ms;
        t.sum.block_count += s->block_count;
        if (s->block_max_ms > t.sum.block_max_ms)
            t.sum.block_max_ms = s->block_max_ms;
        if (w->type == WORKER_PRODUCER) {
            t.producers++;
            t.producer_blocked_ms += blocked_ms(s);
        } else {
            t.consumers++;
            t.consumer_blocked_ms += blocked_ms(s);
        }
    }
    for (int i = 0; i < sys->buffer_count; i++) {
        const buffer_t *b = &sys->buffers[i];
        t.remaining += b->count;
        for (int k = 0; k < b->count; k++)
            t.remaining_sum += b->data[(b->head + k) % b->capacity].value;
        t.acquisitions += b->acquisitions;
        t.contended += b->contended;
        t.removals += b->removals;
        t.residency_ms += b->residency_ms;
        t.violations += atomic_load(&b->violations);
    }
    return t;
}

/* Yarış durumu olsaydı öğeler kaybolur, çoğalır veya bozulurdu. Üç bağımsız
 * denetim yapılır. Her aktarım değeri 1 artırdığı için toplama eklenir. */
static bool verify(const totals_t *t)
{
    int64_t out_count = t->sum.finished + t->sum.dropped + t->remaining;
    int64_t in_sum = t->sum.produced_sum + t->sum.transferred;
    int64_t out_sum = t->sum.finished_sum + t->sum.dropped_sum + t->remaining_sum;
    bool count_ok = t->sum.produced == out_count;
    bool sum_ok = in_sum == out_sum;
    bool excl_ok = t->violations == 0;

    log_plain("\n--- Senkronizasyon doğrulaması ---\n");
    log_plain("Öğe sayısı korunumu : %lld üretilen = %lld çıkan + %lld bırakılan + %lld kalan -> %s\n",
              (long long)t->sum.produced, (long long)t->sum.finished, (long long)t->sum.dropped,
              (long long)t->remaining, count_ok ? "DOĞRU" : "HATALI");
    log_plain("Değer toplamı       : giren %lld, çıkan %lld -> %s\n", (long long)in_sum,
              (long long)out_sum, sum_ok ? "DOĞRU" : "HATALI");
    log_plain("Karşılıklı dışlama  : %lld kritik bölge girişinde %d ihlal -> %s\n",
              (long long)t->acquisitions, t->violations, excl_ok ? "DOĞRU" : "HATALI");
    return count_ok && sum_ok && excl_ok;
}

/* CSV dosyasına bir satır ekler; dosya boşsa önce başlığı yazar. */
static void append_csv(const char *path, const char *label, const totals_t *t,
                       const monitor_stats_t *mon, double sec, double cpu_pct)
{
    FILE *f = fopen(path, "ab");
    if (!f) {
        fprintf(stderr, "UYARI: CSV dosyası açılamadı: %s\n", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0)
        fprintf(f, "deney,sure_s,uretilen,tuketim_islemi,cikan,uretim_hizi,tuketim_hizi,"
                   "ort_kilit_bekleme_ms,ort_semafor_bekleme_ms,uretici_bloke_yuzde,"
                   "tuketici_bloke_yuzde,maks_bloke_ms,ort_tamponda_kalma_ms,kilit_alimi,"
                   "cekismeli_alim,cpu_yuzde,kilitlenme,kilitlenme_dk,ort_tespit_ms\n");
    double ms = sec * 1000.0;
    fprintf(f, "%s,%.3f,%lld,%lld,%lld,%.2f,%.2f,%.4f,%.3f,%.2f,%.2f,%.1f,%.3f,%lld,%lld,%.3f,%lld,%.2f,%.1f\n",
            label, sec, (long long)t->sum.produced, (long long)t->sum.removed,
            (long long)t->sum.finished, ratio((double)t->sum.produced, sec),
            ratio((double)t->sum.removed, sec),
            ratio(t->sum.lock_wait_ms, (double)t->sum.lock_ops),
            ratio(t->sum.sem_wait_ms, (double)t->sum.sem_ops),
            100.0 * ratio(t->producer_blocked_ms, ms * t->producers),
            100.0 * ratio(t->consumer_blocked_ms, ms * t->consumers), t->sum.block_max_ms,
            ratio(t->residency_ms, (double)t->removals), (long long)t->acquisitions,
            (long long)t->contended, cpu_pct, (long long)mon->deadlocks,
            ratio((double)mon->deadlocks * 60.0, sec),
            ratio(mon->detect_latency_ms, (double)mon->deadlocks));
    fclose(f);
}

bool metrics_report(const system_t *sys, const monitor_stats_t *mon, double elapsed_ms,
                    double cpu_ms, const char *label, const char *csv_path)
{
    totals_t t = collect(sys);
    double sec = elapsed_ms / 1000.0;
    double cpu_pct = 100.0 * ratio(cpu_ms, elapsed_ms);

    log_plain("\n==================== SONUÇ ÖZETİ: %s ====================\n", label);
    log_plain("Çalışma süresi            : %.3f s (%d üretici, %d tüketici)\n", sec, t.producers,
              t.consumers);

    log_plain("\n--- Verim (throughput) ---\n");
    log_plain("Üretilen öğe              : %lld (%.2f öğe/s)\n", (long long)t.sum.produced,
              ratio((double)t.sum.produced, sec));
    log_plain("Tüketim işlemi            : %lld (%.2f işlem/s)\n", (long long)t.sum.removed,
              ratio((double)t.sum.removed, sec));
    log_plain("  bunun aktarımı          : %lld\n", (long long)t.sum.transferred);
    log_plain("  sistemden çıkan         : %lld (%.2f öğe/s)\n", (long long)t.sum.finished,
              ratio((double)t.sum.finished, sec));

    log_plain("\n--- Bekleme ve bloke olma ---\n");
    log_plain("Ort. kilit bekleme        : %.4f ms / istek\n",
              ratio(t.sum.lock_wait_ms, (double)t.sum.lock_ops));
    log_plain("Ort. semafor bekleme      : %.3f ms / istek (tampon dolu/boş)\n",
              ratio(t.sum.sem_wait_ms, (double)t.sum.sem_ops));
    log_plain("Öğenin tamponda kalışı    : %.3f ms (ortalama)\n",
              ratio(t.residency_ms, (double)t.removals));
    log_plain("Üretici bloke oranı       : %%%.2f\n",
              100.0 * ratio(t.producer_blocked_ms, elapsed_ms * t.producers));
    log_plain("Tüketici bloke oranı      : %%%.2f\n",
              100.0 * ratio(t.consumer_blocked_ms, elapsed_ms * t.consumers));
    log_plain("En uzun tek bloke         : %.1f ms\n", t.sum.block_max_ms);
    log_plain("CPU kullanımı             : %%%.3f (tek çekirdeğe göre)\n", cpu_pct);

    log_plain("\n--- Kilitlenme ve çekişme ---\n");
    log_plain("Tespit edilen kilitlenme  : %lld (dakikada %.2f)\n", (long long)mon->deadlocks,
              ratio((double)mon->deadlocks * 60.0, sec));
    if (mon->deadlocks > 0) {
        log_plain("Kurtarma ile çözülen      : %lld\n", (long long)mon->recoveries);
        log_plain("İlk kilitlenme            : %.1f ms\n", mon->first_at_ms);
        log_plain("Tespit süresi             : ort. %.1f ms, en fazla %.1f ms\n",
                  ratio(mon->detect_latency_ms, (double)mon->deadlocks), mon->detect_latency_max);
    }
    log_plain("Çekişmeli kilit alımı     : %lld / %lld (%%%.2f)\n", (long long)t.contended,
              (long long)t.acquisitions, 100.0 * ratio((double)t.contended, (double)t.acquisitions));
    log_plain("Çekişme olayı (2+ bekleyen): %lld, aynı kilitte en çok bekleyen: %d\n",
              (long long)mon->contention_events, mon->max_lock_waiters);
    log_plain("Uzun süreli bloke (>1 s)  : %lld\n", (long long)mon->long_blocks);
    log_plain("İzleyici tarama sayısı    : %lld\n", (long long)mon->scans);

    log_plain("\n--- İş parçacıkları ---\n");
    log_plain("ad      tür       işlem   bloke sayısı   toplam bloke(ms)   en uzun(ms)   geri alma\n");
    for (int i = 0; i < sys->worker_count; i++) {
        const worker_t *w = &sys->workers[i];
        const worker_stats_t *s = &w->stats;
        bool producer = w->type == WORKER_PRODUCER;
        log_plain("%-7s %s %6lld %14lld %18.1f %13.1f %11lld\n", w->name,
                  producer ? "üretici " : "tüketici", (long long)(producer ? s->produced : s->removed),
                  (long long)s->block_count, blocked_ms(s), s->block_max_ms, (long long)s->aborts);
    }

    log_plain("\n--- Tamponlar ---\n");
    for (int i = 0; i < sys->buffer_count; i++) {
        const buffer_t *b = &sys->buffers[i];
        log_plain("%s[%d]: en yüksek doluluk %d, bitişte kalan %d, kilit alımı %lld, "
                  "ort. kilit bekleme %.4f ms\n",
                  b->name, b->capacity, b->max_count, b->count, (long long)b->acquisitions,
                  ratio(b->lock_wait_ms, (double)b->acquisitions));
    }

    if (csv_path)
        append_csv(csv_path, label, &t, mon, sec, cpu_pct);
    return verify(&t);
}
