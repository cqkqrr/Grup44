/*
 * logger.h - Olay kayıt (log) sistemi
 *
 * İş parçacıkları mesajı yalnızca bellekteki bir tampona yazar; diske ve
 * terminale yazma işini ayrı bir yazıcı iş parçacığı yapar. Böylece yavaş
 * terminal çıktısı kritik bölgelerin süresini uzatmaz ve ölçümleri bozmaz.
 */
#ifndef LOGGER_H
#define LOGGER_H

#include <stdbool.h>

#include "utils.h"

typedef enum {
    LOG_SYSTEM,   /* Başlangıç, bitiş, özet                              */
    LOG_PRODUCE,  /* Bir öğenin üretilmesi                               */
    LOG_CONSUME,  /* Bir öğenin tüketilmesi                              */
    LOG_SYNC,     /* Kilit alma/bırakma, semafor beklemeleri             */
    LOG_DEADLOCK, /* Kilitlenme tespiti ve kurtarma                      */
    LOG_MONITOR   /* Kaynak çekişmesi, uzun bloke ve tekrar eden ayrıntı */
} log_category_t;

/* file_path NULL ise dosyaya yazılmaz. quiet ise terminalde yalnızca
 * LOG_SYSTEM ve LOG_DEADLOCK görünür; dosyaya her zaman tüm olaylar yazılır. */
bool logger_start(const char *file_path, bool quiet);

/* Kalan mesajları yazar, yazıcı iş parçacığını bitirir, dosyayı kapatır. */
void logger_stop(void);

/* Tek satırlık olay kaydı: [zaman] [tür] mesaj */
void log_event(log_category_t cat, const char *fmt, ...) PRINTF_CHECK(2, 3);

/* Zaman damgası eklemeden, hem terminale hem dosyaya düz metin yazar. */
void log_plain(const char *fmt, ...) PRINTF_CHECK(1, 2);

#endif
