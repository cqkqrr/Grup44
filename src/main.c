/*
 * main.c - Programın giriş noktası
 *
 * Akış: yapılandırmayı oku -> tamponları kur -> izleyiciyi ve işçileri
 * başlat -> süre dolana kadar bekle -> herkesi durdur -> sonuçları raporla.
 *
 * Çıkış kodları: 0 başarılı, 1 kullanım/yapılandırma/kaynak hatası,
 *                2 senkronizasyon doğrulaması başarısız
 */
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "buffer.h"
#include "common/logger.h"
#include "common/utils.h"
#include "config.h"
#include "consumer.h"
#include "deadlock.h"
#include "metrics.h"
#include "producer.h"

/* Komut satırı seçenekleri. */
typedef struct {
    const char *config_path;
    const char *log_path;
    const char *csv_path;
    bool quiet;
} options_t;

/* Yığın (stack) yerine statik bellek: yapı oldukça büyüktür. */
static system_t g_system;

/* Ctrl+C: verileri kaybetmeden düzenli kapanışı başlatır. */
static void on_interrupt(int sig)
{
    (void)sig;
    request_stop();
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Kullanım: %s <yapılandırma dosyası> [seçenekler]\n"
            "  -q          terminalde yalnızca sistem ve kilitlenme olaylarını göster\n"
            "  -l <dosya>  tüm olayları log dosyasına yaz\n"
            "  -c <dosya>  sonuç metriklerini CSV dosyasına ekle\n",
            prog);
}

static bool parse_args(int argc, char **argv, options_t *opt)
{
    memset(opt, 0, sizeof *opt);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-q") == 0)
            opt->quiet = true;
        else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc)
            opt->log_path = argv[++i];
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc)
            opt->csv_path = argv[++i];
        else if (argv[i][0] != '-' && !opt->config_path)
            opt->config_path = argv[i];
        else
            return false;
    }
    return opt->config_path != NULL;
}

/* "configs/deney1.conf" -> "deney1" */
static void make_label(const char *path, char *out, size_t cap)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    snprintf(out, cap, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out)
        *dot = '\0';
}

/* Yapılandırmayı çalışır durumdaki sisteme dönüştürür. */
static bool system_init(system_t *sys, const config_t *cfg)
{
    for (int i = 0; i < cfg->buffer_count; i++) {
        if (!buffer_init(&sys->buffers[i], i, cfg->buffers[i].name, cfg->buffers[i].capacity)) {
            fprintf(stderr, "HATA: %s tamponu oluşturulamadı\n", cfg->buffers[i].name);
            return false;
        }
        sys->buffer_count++;
    }
    for (int i = 0; i < cfg->worker_count; i++) {
        const worker_config_t *wc = &cfg->workers[i];
        worker_t *w = &sys->workers[i];
        w->index = i;
        strcpy(w->name, wc->name);
        w->type = wc->type;
        w->in = wc->in == NO_BUFFER ? NULL : &sys->buffers[wc->in];
        w->out = wc->out == NO_BUFFER ? NULL : &sys->buffers[wc->out];
        w->period_ms = wc->period_ms;
        w->nested = cfg->nested;
        w->hold_ms = cfg->hold_ms;
        w->state = STATE_RUNNING;
    }
    sys->worker_count = cfg->worker_count;
    return true;
}

static void system_destroy(system_t *sys)
{
    for (int i = 0; i < sys->buffer_count; i++)
        buffer_destroy(&sys->buffers[i]);
}

/* İşçileri başlatır; başlatılabilen işçi sayısını döndürür. */
static int start_workers(system_t *sys)
{
    for (int i = 0; i < sys->worker_count; i++) {
        worker_t *w = &sys->workers[i];
        void *(*entry)(void *) = w->type == WORKER_PRODUCER ? producer_main : consumer_main;
        if (pthread_create(&w->thread, NULL, entry, w) != 0) {
            fprintf(stderr, "HATA: %s iş parçacığı oluşturulamadı\n", w->name);
            return i;
        }
    }
    return sys->worker_count;
}

/* Sistemi süre dolana (veya Ctrl+C'ye) kadar çalıştırır ve raporlar. */
static int run_system(const options_t *opt, const config_t *cfg, const char *label)
{
    if (!monitor_start(&g_system, cfg->detect_ms, cfg->recover)) {
        fprintf(stderr, "HATA: izleyici iş parçacığı oluşturulamadı\n");
        return 1;
    }
    double start = now_ms();
    int started = start_workers(&g_system);
    if (started == g_system.worker_count) {
        double end = start + (double)cfg->duration_s * 1000.0;
        for (double left = end - now_ms(); left > 0 && !stop_requested(); left = end - now_ms())
            sleep_ms(left < 100 ? (long)left + 1 : 100);
    }
    request_stop();
    for (int i = 0; i < started; i++)
        pthread_join(g_system.workers[i].thread, NULL);
    double elapsed = now_ms() - start;

    monitor_stats_t mon;
    monitor_join(&mon);
    if (started != g_system.worker_count)
        return 1;

    log_event(LOG_SYSTEM, "Süre doldu, tüm iş parçacıkları düzgün biçimde sonlandı");
    bool ok = metrics_report(&g_system, &mon, elapsed, process_cpu_ms(), label, opt->csv_path);
    return ok ? 0 : 2;
}

int main(int argc, char **argv)
{
    platform_init();

    options_t opt;
    config_t cfg;
    if (!parse_args(argc, argv, &opt)) {
        print_usage(argv[0]);
        return 1;
    }
    if (!config_load(opt.config_path, &cfg))
        return 1;
    if (!logger_start(opt.log_path, opt.quiet))
        return 1;
    signal(SIGINT, on_interrupt);

    char label[64];
    make_label(opt.config_path, label, sizeof label);
    log_event(LOG_SYSTEM, "Yapılandırma: %s | %d tampon, %d iş parçacığı, %ld s | kilitleme: %s | kurtarma: %s",
              opt.config_path, cfg.buffer_count, cfg.worker_count, cfg.duration_s,
              cfg.nested ? "nested" : "safe", cfg.recover ? "açık" : "kapalı");

    int code = 1;
    if (system_init(&g_system, &cfg))
        code = run_system(&opt, &cfg, label);
    system_destroy(&g_system);
    logger_stop();
    platform_cleanup();
    return code;
}
