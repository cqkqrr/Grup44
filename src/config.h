/*
 * config.h - Yapılandırma dosyası ayrıştırıcısı
 *
 * Desteklenen satırlar ("//" sonrası açıklamadır):
 *   A[22]        A tamponunun boyutu
 *   t:20         çalışma süresi (saniye)
 *   P1>A         P1 üreticisi A'ya yazar
 *   A>C1         C1 tüketicisi A'dan okur
 *   B>C3>A       C3 tüketicisi B'den okur, A'ya yazar
 *   P1:2         P1'in aralığı/süresi (milisaniye)
 *
 * Projeye eklenen isteğe bağlı ayarlar:
 *   lock:safe | lock:nested   aktaran tüketicinin kilitleme biçimi
 *   hold:1                    nested kipte iki kilit arasındaki bekleme (ms)
 *   recover:on | recover:off  kilitlenme bulununca kurtarma yapılsın mı
 *   detect:50                 kilitlenme tarama aralığı (ms)
 */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>

#include "types.h"

typedef struct {
    char name[MAX_NAME];
    int capacity;
} buffer_config_t;

typedef struct {
    char name[MAX_NAME];
    worker_type_t type;
    int in;         /* Girdi tamponu indeksi veya NO_BUFFER */
    int out;        /* Çıktı tamponu indeksi veya NO_BUFFER */
    long period_ms;
} worker_config_t;

typedef struct {
    buffer_config_t buffers[MAX_BUFFERS];
    int buffer_count;
    worker_config_t workers[MAX_WORKERS];
    int worker_count;
    long duration_s;
    bool nested;
    long hold_ms;
    bool recover;
    long detect_ms;
} config_t;

/* Dosyayı okur ve doğrular. Hata varsa satır numarasıyla stderr'e yazar
 * ve false döndürür. */
bool config_load(const char *path, config_t *cfg);

#endif
