/*
 * deadlock.c - Kilitlenme tespiti, izleme ve kurtarma
 */
#include "deadlock.h"

#include <stdio.h>
#include <string.h>

#include "common/logger.h"
#include "common/utils.h"
#include "sync.h"

/* Bu süreden uzun bekleyen işçi "uzun süre bloke" olarak raporlanır. */
#define LONG_BLOCK_MS 1000.0

/* İlk birkaç kilitlenme terminalde ayrıntılı gösterilir; sonrakilerin
 * ayrıntısı yalnızca log dosyasına yazılır. */
#define VERBOSE_DEADLOCKS 3

static system_t *g_sys;
static long g_period_ms;
static bool g_recover;
static pthread_t g_thread;
static monitor_stats_t g_stats;
static double g_start_ms;

/* ------------------------------------------------------------------ */
/* Saf analiz                                                          */
/* ------------------------------------------------------------------ */

static bool is_waiting(const worker_snap_t *w)
{
    return w->state == STATE_WAIT_LOCK || w->state == STATE_WAIT_SLOT ||
           w->state == STATE_WAIT_ITEM;
}

/* j işçisi, i'nin beklediği kaynağı serbest bırakabilir mi?
 *   - kilit bekleniyorsa : yalnızca kilidin sahibi
 *   - boş yer bekleniyorsa: o tampondan okuyan herhangi bir işçi
 *   - öğe bekleniyorsa   : o tampona yazan herhangi bir işçi
 * Bu ilişki bekleme grafiğinin i -> j kenarıdır. */
static bool can_release(const snapshot_t *s, int i, int j)
{
    const worker_snap_t *w = &s->workers[i], *other = &s->workers[j];
    if (i == j || other->state == STATE_DONE)
        return false;
    switch (w->state) {
    case STATE_WAIT_LOCK:
        return s->lock_owner[w->wait_buf] == j;
    case STATE_WAIT_SLOT:
        return other->in == w->wait_buf;
    case STATE_WAIT_ITEM:
        return other->out == w->wait_buf;
    default:
        return false;
    }
}

/* Graf indirgeme: ilerleyebilenler sabit noktaya ulaşana kadar elenir. */
static void find_stuck(const snapshot_t *s, analysis_t *a)
{
    bool can_progress[MAX_WORKERS];
    for (int i = 0; i < s->worker_count; i++) {
        const worker_snap_t *w = &s->workers[i];
        /* Sahibi olmayan bir kilidi bekleyen işçi onu almak üzeredir. */
        can_progress[i] = !is_waiting(w) || (w->state == STATE_WAIT_LOCK &&
                                             s->lock_owner[w->wait_buf] == NO_OWNER);
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < s->worker_count; i++) {
            for (int j = 0; j < s->worker_count && !can_progress[i]; j++) {
                if (can_progress[j] && can_release(s, i, j)) {
                    can_progress[i] = true;
                    changed = true;
                }
            }
        }
    }
    a->stuck_count = 0;
    for (int i = 0; i < s->worker_count; i++) {
        a->stuck[i] = !can_progress[i];
        a->stuck_count += a->stuck[i];
    }
}

/* start düğümünden geçen en kısa döngüyü genişlik öncelikli arama (BFS) ile
 * bulur. Döngü uzunluğunu, yoksa 0 döndürür; düğümleri sırayla out'a yazar. */
static int shortest_cycle_from(const snapshot_t *s, const analysis_t *a, int start, int *out)
{
    int queue[MAX_WORKERS], parent[MAX_WORKERS];
    bool seen[MAX_WORKERS] = { false };
    int head = 0, tail = 0;
    queue[tail++] = start;
    seen[start] = true;
    parent[start] = -1;
    while (head < tail) {
        int node = queue[head++];
        for (int next = 0; next < s->worker_count; next++) {
            if (!a->stuck[next] || !can_release(s, node, next))
                continue;
            if (next == start) { /* Başlangıca dönüldü: yolu geriye doğru çıkar */
                int len = 0;
                for (int n = node; n != -1; n = parent[n])
                    len++;
                for (int n = node, k = len - 1; n != -1; n = parent[n])
                    out[k--] = n;
                return len;
            }
            if (!seen[next]) {
                seen[next] = true;
                parent[next] = node;
                queue[tail++] = next;
            }
        }
    }
    return 0;
}

void deadlock_analyze(const snapshot_t *s, analysis_t *a)
{
    memset(a, 0, sizeof *a);
    find_stuck(s, a);
    /* Tüm takılmış işçilerden başlayarak en kısa döngü seçilir; kullanıcıya
     * kilitlenmenin özünü en yalın biçimde gösterir. */
    for (int i = 0; i < s->worker_count && a->stuck_count > 0; i++) {
        int cycle[MAX_WORKERS];
        int len = a->stuck[i] ? shortest_cycle_from(s, a, i, cycle) : 0;
        if (len > 0 && (a->cycle_len == 0 || len < a->cycle_len)) {
            a->cycle_len = len;
            memcpy(a->cycle, cycle, (size_t)len * sizeof *cycle);
        }
    }
}

/* ------------------------------------------------------------------ */
/* İzleyici iş parçacığı                                               */
/* ------------------------------------------------------------------ */

/* Tüm durumların tutarlı bir kopyasını alır. */
static void take_snapshot(snapshot_t *s)
{
    monitor_lock();
    s->worker_count = g_sys->worker_count;
    s->buffer_count = g_sys->buffer_count;
    for (int i = 0; i < s->worker_count; i++) {
        const worker_t *w = &g_sys->workers[i];
        s->workers[i] = (worker_snap_t){
            .state = w->state,
            .wait_buf = w->wait_buf ? w->wait_buf->index : NO_BUFFER,
            .in = w->in ? w->in->index : NO_BUFFER,
            .out = w->out ? w->out->index : NO_BUFFER,
            .wait_seq = w->wait_seq,
            .wait_since = w->wait_since,
            .abort_count = w->abort_count,
        };
    }
    for (int b = 0; b < s->buffer_count; b++)
        s->lock_owner[b] = g_sys->buffers[b].owner;
    monitor_unlock();
}

static bool holds_lock(const snapshot_t *s, int worker)
{
    for (int b = 0; b < s->buffer_count; b++)
        if (s->lock_owner[b] == worker)
            return true;
    return false;
}

/* Beklenen kaynağı okunur metne çevirir. */
static void describe_wait(const snapshot_t *s, int i, char *out, size_t cap)
{
    const worker_snap_t *w = &s->workers[i];
    const char *buf = g_sys->buffers[w->wait_buf].name;
    if (w->state == STATE_WAIT_LOCK)
        snprintf(out, cap, "%s kilidini", buf);
    else if (w->state == STATE_WAIT_SLOT)
        snprintf(out, cap, "%s tamponunda boş yer", buf);
    else
        snprintf(out, cap, "%s tamponunda öğe", buf);
}

/* İşçinin tuttuğu kilitleri listeler. */
static void describe_held(const snapshot_t *s, int i, char *out, size_t cap)
{
    size_t len = 0;
    out[0] = '\0';
    for (int b = 0; b < s->buffer_count; b++)
        if (s->lock_owner[b] == i && len < cap)
            len += (size_t)snprintf(out + len, cap - len, "%s%s", len ? ", " : "",
                                    g_sys->buffers[b].name);
    if (len == 0)
        snprintf(out, cap, "yok");
}

/* Döngüdeki işçiler arasından kurban seçer. Kilit tutan işçi önceliklidir,
 * çünkü vazgeçmesi doğrudan bir kaynağı serbest bırakır. Hiçbiri kilit
 * tutmuyorsa elinde öğe olan aktarıcı tüketici seçilir. Eşitlikte daha az
 * kurban edilmiş olan alınır; böylece aynı işçi sürekli aç kalmaz. */
static int choose_victim(const snapshot_t *s, const analysis_t *a)
{
    int best = -1, best_score = 0;
    for (int k = 0; k < a->cycle_len; k++) {
        int i = a->cycle[k];
        const worker_snap_t *w = &s->workers[i];
        int score;
        if (holds_lock(s, i))
            score = 2;
        else if (w->state == STATE_WAIT_SLOT && w->in != NO_BUFFER)
            score = 1;
        else
            continue; /* Vazgeçmesi hiçbir şeyi çözmez */
        if (best < 0 || score > best_score ||
            (score == best_score && w->abort_count < s->workers[best].abort_count)) {
            best = i;
            best_score = score;
        }
    }
    return best;
}

/* Kurbana "vazgeç" isteği gönderir. Bekleme numarası değiştiyse işçi bu
 * arada ilerlemiştir; o zaman dokunulmaz. */
static bool abort_victim(const snapshot_t *s, int victim)
{
    bool ok = false;
    worker_t *w = &g_sys->workers[victim];
    monitor_lock();
    if (w->state != STATE_RUNNING && w->wait_seq == s->workers[victim].wait_seq) {
        w->abort_count++;
        atomic_store(&w->abort_requested, true);
        ok = true;
    }
    monitor_unlock();
    return ok;
}

/* Tespit edilen kilitlenmeyi kullanıcıya gösterir. */
static void report_deadlock(const snapshot_t *s, const analysis_t *a, double latency)
{
    log_category_t detail = g_stats.deadlocks <= VERBOSE_DEADLOCKS ? LOG_DEADLOCK : LOG_MONITOR;
    char chain[384], waits[96], held[96];
    size_t len = 0;
    for (int k = 0; k <= a->cycle_len && len < sizeof chain; k++)
        len += (size_t)snprintf(chain + len, sizeof chain - len, "%s%s", k ? " -> " : "",
                                g_sys->workers[a->cycle[k % a->cycle_len]].name);
    log_event(LOG_DEADLOCK, "*** KİLİTLENME #%lld *** döngüsel bekleme: %s (tespit süresi %.1f ms)",
              (long long)g_stats.deadlocks, chain, latency);

    for (int k = 0; k < a->cycle_len; k++) {
        int i = a->cycle[k];
        describe_wait(s, i, waits, sizeof waits);
        describe_held(s, i, held, sizeof held);
        log_event(detail, "    döngüde: %s | tuttuğu kilit: %s | %s bekliyor",
                  g_sys->workers[i].name, held, waits);
    }
    for (int i = 0; i < s->worker_count; i++) {
        bool in_cycle = false;
        for (int k = 0; k < a->cycle_len; k++)
            in_cycle |= a->cycle[k] == i;
        if (a->stuck[i] && !in_cycle) {
            describe_wait(s, i, waits, sizeof waits);
            log_event(detail, "    etkilenen (bloke): %s | %s bekliyor", g_sys->workers[i].name, waits);
        }
    }
}

/* Döngüdeki herkes önceki taramada da AYNI beklemede takılı mıydı?
 * Kilitlenme kalıcı bir durumdur; iki taramada doğrulamak, durum kaydı
 * henüz güncellenmemiş bir işçinin yanlış alarma yol açmasını önler. */
static bool is_confirmed(const snapshot_t *now, const analysis_t *a, const snapshot_t *prev,
                         const analysis_t *prev_a)
{
    for (int k = 0; k < a->cycle_len; k++) {
        int i = a->cycle[k];
        if (!prev_a->stuck[i] || prev->workers[i].wait_seq != now->workers[i].wait_seq)
            return false;
    }
    return true;
}

static void handle_deadlock(const snapshot_t *s, const analysis_t *a, double *reported_since)
{
    /* Döngü, son katılan işçinin beklemeye başladığı anda oluşur. */
    double formed = 0.0;
    for (int k = 0; k < a->cycle_len; k++) {
        double since = s->workers[a->cycle[k]].wait_since;
        if (since > formed)
            formed = since;
    }
    if (formed == *reported_since)
        return; /* Kurtarma kapalıyken aynı kilitlenmeyi tekrar sayma */
    *reported_since = formed;

    double latency = now_ms() - formed;
    g_stats.deadlocks++;
    g_stats.detect_latency_ms += latency;
    if (latency > g_stats.detect_latency_max)
        g_stats.detect_latency_max = latency;
    if (g_stats.deadlocks == 1)
        g_stats.first_at_ms = formed - g_start_ms;
    report_deadlock(s, a, latency);

    if (!g_recover) {
        log_event(LOG_DEADLOCK, "    kurtarma kapalı: döngüdeki işçiler süre bitene kadar bloke kalacak");
        return;
    }
    int victim = choose_victim(s, a);
    if (victim >= 0 && abort_victim(s, victim)) {
        g_stats.recoveries++;
        log_event(g_stats.deadlocks <= VERBOSE_DEADLOCKS ? LOG_DEADLOCK : LOG_MONITOR,
                  "    kurtarma: %s kurban seçildi, işlemi geri alınıyor", g_sys->workers[victim].name);
    }
}

/* Kaynak çekişmesi: aynı kilidi iki veya daha fazla işçi bekliyor. */
static void watch_contention(const snapshot_t *s, bool *active)
{
    for (int b = 0; b < s->buffer_count; b++) {
        int waiters = 0;
        for (int i = 0; i < s->worker_count; i++)
            waiters += s->workers[i].state == STATE_WAIT_LOCK && s->workers[i].wait_buf == b;
        if (waiters > g_stats.max_lock_waiters)
            g_stats.max_lock_waiters = waiters;
        if (waiters >= 2 && !active[b]) {
            int owner = s->lock_owner[b];
            g_stats.contention_events++;
            log_event(LOG_MONITOR, "Kaynak çekişmesi: %s kilidini %d işçi bekliyor (sahibi: %s)",
                      g_sys->buffers[b].name, waiters,
                      owner == NO_OWNER ? "yok" : g_sys->workers[owner].name);
        }
        active[b] = waiters >= 2;
    }
}

/* Uzun süredir bloke olan işçileri her bekleme için bir kez raporlar. */
static void watch_long_blocks(const snapshot_t *s, uint64_t *reported_seq)
{
    double now = now_ms();
    for (int i = 0; i < s->worker_count; i++) {
        const worker_snap_t *w = &s->workers[i];
        if (!is_waiting(w) || reported_seq[i] == w->wait_seq || now - w->wait_since < LONG_BLOCK_MS)
            continue;
        char waits[96];
        describe_wait(s, i, waits, sizeof waits);
        reported_seq[i] = w->wait_seq;
        g_stats.long_blocks++;
        log_event(LOG_MONITOR, "Uzun süre bloke: %s, %.0f ms'dir %s bekliyor", g_sys->workers[i].name,
                  now - w->wait_since, waits);
    }
}

static void *monitor_main(void *arg)
{
    (void)arg;
    static snapshot_t snaps[2];
    static analysis_t results[2];
    bool contention_active[MAX_BUFFERS] = { false };
    uint64_t reported_seq[MAX_WORKERS] = { 0 };
    double reported_since = -1.0;
    int cur = 0;

    while (!stop_requested()) {
        sleep_ms(g_period_ms);
        if (stop_requested())
            break;
        int prev = cur;
        cur = 1 - cur;
        take_snapshot(&snaps[cur]);
        deadlock_analyze(&snaps[cur], &results[cur]);
        g_stats.scans++;
        watch_contention(&snaps[cur], contention_active);
        watch_long_blocks(&snaps[cur], reported_seq);
        if (results[cur].cycle_len > 0 &&
            is_confirmed(&snaps[cur], &results[cur], &snaps[prev], &results[prev]))
            handle_deadlock(&snaps[cur], &results[cur], &reported_since);
    }
    return NULL;
}

bool monitor_start(system_t *sys, long period_ms, bool recover)
{
    g_sys = sys;
    g_period_ms = period_ms;
    g_recover = recover;
    g_start_ms = now_ms();
    memset(&g_stats, 0, sizeof g_stats);
    return pthread_create(&g_thread, NULL, monitor_main, NULL) == 0;
}

void monitor_join(monitor_stats_t *out)
{
    pthread_join(g_thread, NULL);
    *out = g_stats;
}
