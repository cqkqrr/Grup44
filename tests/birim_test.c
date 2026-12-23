/*
 * birim_test.c - Ayrıştırıcı ve kilitlenme analizi için birim testleri
 *
 * Kilitlenme analizi yan etkisiz bir fonksiyon olduğundan, zamanlamaya bağlı
 * kalmadan elle kurulan durumlarla kesin olarak sınanabilir.
 */
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "deadlock.h"

static int g_failed = 0, g_total = 0;

static void check(bool ok, const char *name)
{
    g_total++;
    g_failed += !ok;
    printf("  [%s] %s\n", ok ? "GEÇTİ" : "KALDI", name);
}

/* ---------------- Kilitlenme analizi ---------------- */

/* n işçili, herkesin çalıştığı ve hiçbir kilidin tutulmadığı durum. */
static snapshot_t make_snapshot(int workers, int buffers)
{
    snapshot_t s;
    memset(&s, 0, sizeof s);
    s.worker_count = workers;
    s.buffer_count = buffers;
    for (int i = 0; i < workers; i++) {
        s.workers[i].state = STATE_RUNNING;
        s.workers[i].wait_buf = s.workers[i].in = s.workers[i].out = NO_BUFFER;
    }
    for (int b = 0; b < buffers; b++)
        s.lock_owner[b] = NO_OWNER;
    return s;
}

static void set_wait(snapshot_t *s, int i, worker_state_t st, int buf)
{
    s->workers[i].state = st;
    s->workers[i].wait_buf = buf;
}

static void test_deadlock(void)
{
    analysis_t a;
    snapshot_t s;
    puts("Kilitlenme analizi:");

    s = make_snapshot(3, 2);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 0 && a.cycle_count == 0, "herkes çalışıyorsa kilitlenme yok");

    /* 0: A'yı tutar, B'yi ister; 1: B'yi tutar, A'yı ister; 2: A'yı ister */
    s = make_snapshot(4, 2);
    s.lock_owner[0] = 0;
    s.lock_owner[1] = 1;
    set_wait(&s, 0, STATE_WAIT_LOCK, 1);
    set_wait(&s, 1, STATE_WAIT_LOCK, 0);
    set_wait(&s, 2, STATE_WAIT_LOCK, 0);
    deadlock_analyze(&s, &a);
    check(a.cycle_count == 1 && a.cycles[0].len == 2, "zıt sıralı iki kilit döngü oluşturur");
    check(a.stuck_count == 3 && a.stuck[2] && !a.stuck[3],
          "döngü dışındaki bloke işçi etkilenen sayılır, çalışan sayılmaz");

    /* Zincir: 0 -> 1 -> 2, 2 çalışıyor */
    s = make_snapshot(3, 2);
    s.lock_owner[0] = 1;
    s.lock_owner[1] = 2;
    set_wait(&s, 0, STATE_WAIT_LOCK, 0);
    set_wait(&s, 1, STATE_WAIT_LOCK, 1);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 0, "sonu çalışan işçiye varan zincir kilitlenme değildir");

    /* Üç kilitli döngü */
    s = make_snapshot(3, 3);
    for (int i = 0; i < 3; i++) {
        s.lock_owner[i] = i;
        set_wait(&s, i, STATE_WAIT_LOCK, (i + 1) % 3);
    }
    deadlock_analyze(&s, &a);
    check(a.cycle_count == 1 && a.cycles[0].len == 3, "üç işçili döngü bulunur");

    /* Tampon döngüsü: 0 A->B, 1 B->A; ikisi de dolu tampona yazmak ister */
    s = make_snapshot(3, 2);
    s.workers[0].in = 0, s.workers[0].out = 1;
    s.workers[1].in = 1, s.workers[1].out = 0;
    s.workers[2].in = 0; /* A'yı boşaltan çalışan bir tüketici */
    set_wait(&s, 0, STATE_WAIT_SLOT, 1);
    set_wait(&s, 1, STATE_WAIT_SLOT, 0);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 0, "A'yı boşaltan bir işçi varsa dolu tamponlar kilitlenme değildir");
    s.workers[2].state = STATE_DONE;
    deadlock_analyze(&s, &a);
    check(a.cycle_count == 1 && a.cycles[0].len == 2, "boşaltan işçi yoksa dolu tampon döngüsü kilitlenmedir");

    /* Karışık: 0 A kilidini tutup B'de yer bekler, B'nin okuyucusu A'yı bekler */
    s = make_snapshot(2, 2);
    s.workers[0].in = 0, s.workers[0].out = 1;
    s.workers[1].in = 1, s.workers[1].out = 0;
    s.lock_owner[0] = 0;
    s.lock_owner[1] = 1;
    set_wait(&s, 0, STATE_WAIT_SLOT, 1);
    set_wait(&s, 1, STATE_WAIT_LOCK, 0);
    deadlock_analyze(&s, &a);
    check(a.cycle_count == 1 && a.cycles[0].len == 2, "kilit + semafor karışık döngüsü bulunur");

    /* Kısa (1-2) ve uzun (0-1-2) döngü birlikte: kısa olan raporlanmalı.
     * 2, A tamponunda yer bekler; A'nın okuyucuları 0 ve 1'dir. */
    s = make_snapshot(3, 2);
    s.workers[0].in = s.workers[1].in = 0;
    s.lock_owner[0] = 1;
    s.lock_owner[1] = 2;
    set_wait(&s, 0, STATE_WAIT_LOCK, 0);
    set_wait(&s, 1, STATE_WAIT_LOCK, 1);
    set_wait(&s, 2, STATE_WAIT_SLOT, 0);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 3 && a.cycle_count == 1 && a.cycles[0].len == 2, "birden fazla döngüde en kısası seçilir");

    /* İki bağımsız kilitlenme: 0-1 (A, B kilitleri) ve 2-3 (C, D kilitleri).
     * 4, yalnızca ikinci kilitlenme yüzünden bekler. */
    s = make_snapshot(5, 4);
    for (int i = 0; i < 4; i++) {
        s.lock_owner[i] = i;
        set_wait(&s, i, STATE_WAIT_LOCK, i ^ 1);
    }
    set_wait(&s, 4, STATE_WAIT_LOCK, 2);
    deadlock_analyze(&s, &a);
    check(a.cycle_count == 2 && a.cycles[0].len == 2 && a.cycles[1].len == 2,
          "aynı anda oluşan iki bağımsız kilitlenme de bulunur");
    check(!a.cycles[0].affected[4] && a.cycles[1].affected[4] && !a.cycles[1].affected[0],
          "etkilenen işçi yalnızca kendi kilitlenmesinde listelenir");

    /* 0-1 asıl kilitlenme. 2 ve 3 de birbirini bekler, ama 2'yi 0 da
     * serbest bırakabilir: 0-1 çözülürse onlar da çözülür. */
    s = make_snapshot(4, 3);
    s.lock_owner[0] = 0;
    s.lock_owner[1] = 1;
    s.workers[0].in = s.workers[3].in = 2;
    s.workers[2].out = 2;
    set_wait(&s, 0, STATE_WAIT_LOCK, 1);
    set_wait(&s, 1, STATE_WAIT_LOCK, 0);
    set_wait(&s, 2, STATE_WAIT_SLOT, 2);
    set_wait(&s, 3, STATE_WAIT_ITEM, 2);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 4 && a.cycle_count == 1 && a.cycles[0].workers[0] < 2 &&
              a.cycles[0].affected[2] && a.cycles[0].affected[3],
          "başka bir kilitlenmenin sonucu olan döngü ayrıca sayılmaz");

    /* Boş tamponda bekleyen tüketici, uyuyan üretici */
    s = make_snapshot(2, 1);
    s.workers[0].out = 0;
    s.workers[1].in = 0;
    set_wait(&s, 1, STATE_WAIT_ITEM, 0);
    deadlock_analyze(&s, &a);
    check(a.stuck_count == 0, "üreticisi çalışan boş tamponda beklemek kilitlenme değildir");
}

/* ---------------- Ayrıştırıcı ---------------- */

/* Metni geçici dosyaya yazıp ayrıştırır. */
static bool parse_text(const char *text, config_t *cfg)
{
    const char *path = "build/tests/gecici.conf";
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    fputs(text, f);
    fclose(f);
    bool ok = config_load(path, cfg);
    remove(path);
    return ok;
}

static void test_config(void)
{
    static config_t c;
    puts("Yapılandırma ayrıştırıcısı (aşağıdaki HATA satırları beklenir):");
    fflush(stdout);

    bool ok = config_load("configs/ornek.conf", &c);
    check(ok && c.buffer_count == 2 && c.worker_count == 6 && c.duration_s == 20,
          "ödevdeki örnek dosya okunur");
    check(ok && c.buffers[0].capacity == 22 && c.buffers[1].capacity == 12, "tampon boyutları doğru");
    const worker_config_t *c3 = &c.workers[5];
    check(ok && strcmp(c3->name, "C3") == 0 && c3->in == 1 && c3->out == 0 && c3->period_ms == 2,
          "B>C3>A hem tüketir hem üretir");

    ok = config_load("tests/configs/notepad.conf", &c);
    check(ok && c.worker_count == 3 && c.workers[0].period_ms == 1 && c.workers[2].period_ms == 10,
          "BOM, CRLF, boşluk ve karışık satır sırası kabul edilir");

#define BASE "A[2]\nt:1\nP1>A\nA>C1\nA>C2\nP1:1\nC1:1\nC2:1\n"
    check(parse_text(BASE, &c), "en küçük geçerli dosya");
    check(!parse_text("A[2]\nt:1\nP1>A\nA>C1\nP1:1\nC1:1\n", &c), "3'ten az iş parçacığı reddedilir");
    check(!parse_text(BASE "B[0]\n", &c), "sıfır boyutlu tampon reddedilir");
    check(!parse_text(BASE "P2>X\n", &c), "tanımsız tampon reddedilir");
    check(!parse_text(BASE "P1>A\n", &c), "yinelenen iş parçacığı reddedilir");
    check(!parse_text(BASE "A>C3>A\n", &c), "aynı tampona aktarım reddedilir");
    check(!parse_text(BASE "P9:5\n", &c), "bağlantısız süre reddedilir");
    check(!parse_text(BASE "P1:abc\n", &c), "sayı olmayan süre reddedilir");
    check(!parse_text(BASE "merhaba\n", &c), "anlamsız satır reddedilir");
    check(!parse_text(BASE "P2>\n", &c), "eksik bağlantı reddedilir");
    check(!parse_text(BASE "]\n[\n:\n>\n", &c), "yalnız işaretten oluşan satırlar reddedilir");
    check(!parse_text("A[2]\nP1>A\nA>C1\nA>C2\n", &c), "süre (t) eksikse reddedilir");
    check(!config_load("yok.conf", &c), "olmayan dosya reddedilir");
}

int main(void)
{
    test_deadlock();
    test_config();
    printf("\n%d testten %d tanesi geçti\n", g_total, g_total - g_failed);
    return g_failed ? 1 : 0;
}
