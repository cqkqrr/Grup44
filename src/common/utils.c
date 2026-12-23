/*
 * utils.c - Ortak yardımcı fonksiyonların gerçekleştirimi
 */
#include "utils.h"

#include <stdatomic.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 /* Windows 10+ arayüzleri */
#endif
#include <windows.h>
#include <mmsystem.h>
#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAS_TSC 1
#endif
#else
#include <errno.h>
#include <sys/resource.h>
#endif

/* Uzun uykular bu büyüklükte parçalara bölünür; böylece program sonlanırken
 * örneğin 5 saniyelik bir uykunun bitmesi beklenmez. */
#define SLEEP_SLICE_MS 50

/* Atomik olduğu için kilitsiz okunup yazılabilir; sinyal işleyicisinde de güvenlidir. */
static atomic_bool g_stop = false;

#ifdef HAS_TSC
/* Zaman damgası sayacının (TSC) frekansını hesaplamak için başlangıç anı. */
static unsigned long long g_tsc_start;
static double g_tsc_start_ms;
#endif

void platform_init(void)
{
#ifdef _WIN32
    /* Windows'ta Sleep() varsayılan olarak ~15.6 ms adımlarla çalışır.
     * 10 ms'lik aralıkların doğru ölçülmesi için hassasiyet 1 ms yapılır. */
    timeBeginPeriod(1);
    /* Windows 11, penceresi görünmeyen süreçlerde bu isteği yok sayabilir ve
     * 10 ms'lik uykular uzar. Süreç bu kısıtlamanın dışına alınır. Eski
     * sürümlerde çağrı başarısız olur; orada kısıtlama da olmadığı için
     * sonuç denetlenmez. */
    PROCESS_POWER_THROTTLING_STATE throttle = {
        .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        .ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
        .StateMask = 0,
    };
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttle, sizeof throttle);
    /* Türkçe karakterlerin terminalde düzgün görünmesi için. */
    SetConsoleOutputCP(CP_UTF8);
#endif
#ifdef HAS_TSC
    g_tsc_start = __rdtsc();
    g_tsc_start_ms = now_ms();
#endif
}

void platform_cleanup(void)
{
#ifdef _WIN32
    timeEndPeriod(1);
#endif
}

double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

double process_cpu_ms(void)
{
#ifdef HAS_TSC
    /* GetProcessTimes saat kesmelerinde örnekleme yapar; çoğu zaman uyuyan
     * iş parçacıklarının kısa çalışmalarını kaçırır. Bunun yerine sürecin
     * gerçekten harcadığı işlemci çevrimleri okunup süreye çevrilir. */
    ULONG64 cycles;
    double tsc_per_ms = (double)(__rdtsc() - g_tsc_start) / (now_ms() - g_tsc_start_ms);
    if (tsc_per_ms > 0.0 && QueryProcessCycleTime(GetCurrentProcess(), &cycles))
        return (double)cycles / tsc_per_ms;
    return 0.0;
#elif defined(_WIN32)
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0.0;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return (double)(k.QuadPart + u.QuadPart) / 10000.0; /* 100 ns -> ms */
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return 0.0;
    return (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000.0 +
           (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1000.0;
#endif
}

void deadline_after_ms(struct timespec *ts, long ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

/* İşletim sisteminin sleep çağrısını milisaniye duyarlılığıyla sarmalar. */
static void os_sleep(long ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec req = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        /* Sinyal uykuyu böldü: kalan süre kadar uyumaya devam et. */
    }
#endif
}

void sleep_ms(long ms)
{
    while (ms > 0 && !stop_requested()) {
        long part = ms < SLEEP_SLICE_MS ? ms : SLEEP_SLICE_MS;
        /* Son parça çok kısa kalmasın: 60 ms, 50+10 yerine tek seferde uyunur. */
        if (ms - part < SLEEP_SLICE_MS)
            part = ms;
        os_sleep(part);
        ms -= part;
    }
}

void request_stop(void)
{
    atomic_store(&g_stop, true);
}

bool stop_requested(void)
{
    return atomic_load(&g_stop);
}
