/*
 * metrics.h - Performans metriklerinin hesaplanması ve raporlanması
 */
#ifndef METRICS_H
#define METRICS_H

#include <stdbool.h>

#include "deadlock.h"
#include "types.h"

/* Tüm iş parçacıkları bittikten sonra çağrılır. Özeti yazdırır, istenirse
 * csv_path dosyasına tek satırlık sonuç ekler. Senkronizasyon doğrulaması
 * (öğe sayısı, değer toplamı, karşılıklı dışlama) başarılıysa true döner. */
bool metrics_report(const system_t *sys, const monitor_stats_t *mon, double elapsed_ms,
                    double cpu_ms, const char *label, const char *csv_path);

#endif
