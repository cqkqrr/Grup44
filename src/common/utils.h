/*
 * utils.h - Ortak yardımcı fonksiyonlar
 *
 * Zaman ölçümü, uyku, CPU süresi ve "durdurma" bayrağı gibi tüm modüllerin
 * kullandığı araçlar burada toplanır. Windows ile Linux arasındaki farklar
 * yalnızca utils.c içinde ele alınır; diğer modüller taşınabilir kalır.
 */
#ifndef UTILS_H
#define UTILS_H

#include <stdbool.h>
#include <time.h>

/* printf benzeri fonksiyonlarda biçim denetimini açar (MinGW ve Linux için). */
#if defined(__MINGW32__)
#define PRINTF_CHECK(f, a) __attribute__((format(gnu_printf, f, a)))
#else
#define PRINTF_CHECK(f, a) __attribute__((format(printf, f, a)))
#endif

/* Program başında/sonunda çağrılır: zamanlayıcı hassasiyeti, UTF-8 konsol. */
void platform_init(void);
void platform_cleanup(void);

/* Geriye gitmeyen (monotonik) saat; milisaniye döndürür. */
double now_ms(void);

/* Sürecin şimdiye kadar harcadığı toplam CPU süresi (kullanıcı + çekirdek), ms. */
double process_cpu_ms(void);

/* Şu andan ms milisaniye sonrasını mutlak zaman olarak hesaplar
 * (sem_timedwait ve pthread_mutex_timedlock bu biçimi ister). */
void deadline_after_ms(struct timespec *ts, long ms);

/* ms kadar uyur. Durdurma istenirse uzun uykular erken biter. */
void sleep_ms(long ms);

/* Tüm iş parçacıklarının görebildiği durdurma bayrağı. */
void request_stop(void);
bool stop_requested(void);

#endif
