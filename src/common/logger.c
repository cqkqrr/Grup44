/*
 * logger.c - Çift tamponlu (double buffering) log sistemi
 */
#include "logger.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_LEN 512
#define WRITER_PERIOD_MS 40

/* Büyüyebilen metin tamponu. */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} text_t;

/* Terminal ve dosya için ayrı bekleyen metinler; ikisi de g_mutex ile korunur. */
static text_t g_term, g_file_text;
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;

static pthread_t g_writer;
static bool g_started = false;
static atomic_bool g_finish = false;
static FILE *g_file = NULL;
static bool g_quiet = false;
static double g_t0 = 0.0;

static const char *const CATEGORY_NAMES[] = {
    [LOG_SYSTEM] = "SİSTEM    ",   [LOG_PRODUCE] = "ÜRETİM    ",
    [LOG_CONSUME] = "TÜKETİM   ",  [LOG_SYNC] = "SENKRON   ",
    [LOG_DEADLOCK] = "KİLİTLENME", [LOG_MONITOR] = "İZLEME    ",
};

/* Metni tampona ekler; yer yoksa tamponu büyütür. Bellek biterse satır atlanır. */
static void text_append(text_t *t, const char *s, size_t n)
{
    if (t->len + n > t->cap) {
        size_t cap = t->cap ? t->cap : 65536;
        while (cap < t->len + n)
            cap *= 2;
        char *p = realloc(t->data, cap);
        if (!p)
            return;
        t->data = p;
        t->cap = cap;
    }
    memcpy(t->data + t->len, s, n);
    t->len += n;
}

/* Dolu tamponları boşlarıyla değiştirir, yazmayı kilit dışında yapar. */
static void flush_pending(text_t *term, text_t *file)
{
    pthread_mutex_lock(&g_mutex);
    text_t tmp = g_term;
    g_term = *term;
    *term = tmp;
    tmp = g_file_text;
    g_file_text = *file;
    *file = tmp;
    pthread_mutex_unlock(&g_mutex);

    if (term->len) {
        fwrite(term->data, 1, term->len, stdout);
        fflush(stdout);
        term->len = 0;
    }
    if (file->len) {
        if (g_file)
            fwrite(file->data, 1, file->len, g_file);
        file->len = 0;
    }
}

static void *writer_main(void *arg)
{
    (void)arg;
    text_t term = { 0 }, file = { 0 };
    while (!atomic_load(&g_finish)) {
        /* sleep_ms durdurma bayrağında hemen döner; bu yüzden nanosleep. */
        struct timespec ts = { 0, WRITER_PERIOD_MS * 1000000L };
        nanosleep(&ts, NULL);
        flush_pending(&term, &file);
    }
    flush_pending(&term, &file); /* Bitişte kalan son satırlar */
    free(term.data);
    free(file.data);
    return NULL;
}

bool logger_start(const char *file_path, bool quiet)
{
    g_quiet = quiet;
    g_t0 = now_ms();
    if (file_path) {
        g_file = fopen(file_path, "wb");
        if (!g_file) {
            fprintf(stderr, "HATA: log dosyası açılamadı: %s\n", file_path);
            return false;
        }
    }
    if (pthread_create(&g_writer, NULL, writer_main, NULL) != 0) {
        fprintf(stderr, "HATA: log iş parçacığı oluşturulamadı\n");
        if (g_file)
            fclose(g_file);
        g_file = NULL;
        return false;
    }
    g_started = true;
    return true;
}

void logger_stop(void)
{
    if (!g_started)
        return;
    atomic_store(&g_finish, true);
    pthread_join(g_writer, NULL);
    g_started = false;
    if (g_file)
        fclose(g_file);
    g_file = NULL;
    free(g_term.data);
    free(g_file_text.data);
    memset(&g_term, 0, sizeof g_term);
    memset(&g_file_text, 0, sizeof g_file_text);
}

/* snprintf dönüş değerini tampon sınırına çeker. */
static size_t clamp_len(int n, size_t cap)
{
    if (n < 0)
        return 0;
    return (size_t)n < cap ? (size_t)n : cap - 1;
}

/* Metni ilgili hedeflere ekler. g_mutex tutulurken çağrılır. */
static void append_line(const char *s, size_t n, bool to_terminal)
{
    if (to_terminal)
        text_append(&g_term, s, n);
    if (g_file)
        text_append(&g_file_text, s, n);
}

void log_event(log_category_t cat, const char *fmt, ...)
{
    if (!g_started)
        return;
    bool to_terminal = !g_quiet || cat == LOG_SYSTEM || cat == LOG_DEADLOCK;
    if (!to_terminal && !g_file)
        return;

    char msg[LINE_MAX_LEN], stamp[64];
    va_list ap;
    va_start(ap, fmt);
    size_t len = clamp_len(vsnprintf(msg, sizeof msg - 1, fmt, ap), sizeof msg - 1);
    va_end(ap);
    msg[len++] = '\n';

    /* Zaman damgası kilit içinde alınır: satır sırası ile zaman sırası
     * her zaman aynı olur. */
    pthread_mutex_lock(&g_mutex);
    size_t stamp_len = clamp_len(snprintf(stamp, sizeof stamp, "[%10.3f ms] [%s] ",
                                          now_ms() - g_t0, CATEGORY_NAMES[cat]),
                                 sizeof stamp);
    append_line(stamp, stamp_len, to_terminal);
    append_line(msg, len, to_terminal);
    pthread_mutex_unlock(&g_mutex);
}
void log_plain(const char *fmt, ...)
{
    if (!g_started)
        return;
    char line[LINE_MAX_LEN];
    va_list ap;
    va_start(ap, fmt);
    size_t len = clamp_len(vsnprintf(line, sizeof line, fmt, ap), sizeof line);
    va_end(ap);
    pthread_mutex_lock(&g_mutex);
    append_line(line, len, true);
    pthread_mutex_unlock(&g_mutex);
}
