/*
 * config.c - Yapılandırma dosyasının okunması ve doğrulanması
 *
 * İki aşama vardır:
 *   1) Satırlar okunur; bağlantılar ve süreler ham isimlerle saklanır.
 *   2) Dosya bitince isimler çözülür. Böylece satırların sırası önemsizdir;
 *      örneğin "P1:2" satırı "P1>A" satırından önce de gelebilir.
 */
#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE 512
#define MIN_WORKERS 3
#define DEFAULT_PERIOD_MS 10

/* "X>Y" veya "X>Y>Z" satırının ham hali. */
typedef struct {
    char part[3][MAX_NAME];
    int part_count;
    int line;
} raw_link_t;

/* "isim:ms" satırının ham hali. */
typedef struct {
    char name[MAX_NAME];
    long ms;
    int line;
    bool used;
} raw_timing_t;

/* Ayrıştırma sırasında taşınan durum. */
typedef struct {
    const char *path;
    config_t *cfg;
    raw_link_t links[MAX_WORKERS];
    int link_count;
    raw_timing_t timings[MAX_WORKERS];
    int timing_count;
    bool has_duration;
    int errors;
} parser_t;

static void report_error(parser_t *p, int line, const char *msg, const char *detail)
{
    if (line > 0)
        fprintf(stderr, "HATA: %s:%d: %s: %s\n", p->path, line, msg, detail);
    else
        fprintf(stderr, "HATA: %s: %s %s\n", p->path, msg, detail);
    p->errors++;
}

/* Satırdan açıklamayı ve tüm boşlukları siler. */
static void clean_line(char *s)
{
    char *comment = strstr(s, "//");
    if (comment)
        *comment = '\0';
    char *w = s;
    for (char *r = s; *r; r++)
        if (!isspace((unsigned char)*r))
            *w++ = *r;
    *w = '\0';
}

/* Harfle başlayan, harf/rakam/alt çizgi içeren isimler geçerlidir. */
static bool is_valid_name(const char *s)
{
    if (!isalpha((unsigned char)s[0]) || strlen(s) >= MAX_NAME)
        return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '_')
            return false;
    return true;
}

/* Metnin tamamı verilen aralıkta bir tamsayı mı? */
static bool parse_long(const char *s, long min, long max, long *out)
{
    if (!isdigit((unsigned char)s[0]))
        return false;
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || *end != '\0' || v < min || v > max)
        return false;
    *out = v;
    return true;
}

static int find_buffer(const config_t *cfg, const char *name)
{
    for (int i = 0; i < cfg->buffer_count; i++)
        if (strcmp(cfg->buffers[i].name, name) == 0)
            return i;
    return NO_BUFFER;
}

/* A[22] */
static void parse_buffer(parser_t *p, char *s, int line)
{
    config_t *cfg = p->cfg;
    char *open = strchr(s, '[');
    size_t len = strlen(s);
    long cap;
    if (s[len - 1] != ']') {
        report_error(p, line, "']' eksik", s);
        return;
    }
    s[len - 1] = '\0';
    *open = '\0';
    if (!is_valid_name(s)) {
        report_error(p, line, "geçersiz tampon adı", s);
    } else if (!parse_long(open + 1, 1, 100000, &cap)) {
        report_error(p, line, "tampon boyutu 1-100000 arasında bir tamsayı olmalı", open + 1);
    } else if (find_buffer(cfg, s) != NO_BUFFER) {
        report_error(p, line, "tampon iki kez tanımlandı", s);
    } else if (cfg->buffer_count == MAX_BUFFERS) {
        report_error(p, line, "çok fazla tampon", s);
    } else {
        buffer_config_t *b = &cfg->buffers[cfg->buffer_count++];
        strcpy(b->name, s);
        b->capacity = (int)cap;
    }
}

/* P1>A, A>C1, B>C3>A */
static void parse_link(parser_t *p, char *s, int line)
{
    if (p->link_count == MAX_WORKERS) {
        report_error(p, line, "çok fazla iş parçacığı", s);
        return;
    }
    raw_link_t link = { .part_count = 0, .line = line };
    while (s) {
        char *next = strchr(s, '>');
        if (next)
            *next++ = '\0';
        if (link.part_count == 3) {
            report_error(p, line, "bağlantıda en fazla üç isim olabilir", s);
            return;
        }
        if (!is_valid_name(s)) {
            report_error(p, line, "bağlantıda geçersiz isim", *s ? s : "(boş)");
            return;
        }
        strcpy(link.part[link.part_count++], s);
        s = next;
    }
    p->links[p->link_count++] = link;
}

/* t:20, P1:2 ve ek ayarlar */
static void parse_setting(parser_t *p, char *s, int line)
{
    config_t *cfg = p->cfg;
    char *val = strchr(s, ':');
    *val++ = '\0';

    if (strcmp(s, "t") == 0) {
        if (p->has_duration)
            report_error(p, line, "çalışma süresi iki kez verildi", val);
        else if (!parse_long(val, 1, 86400, &cfg->duration_s))
            report_error(p, line, "t değeri 1-86400 saniye olmalı", val);
        p->has_duration = true;
    } else if (strcmp(s, "lock") == 0) {
        if (strcmp(val, "nested") == 0)
            cfg->nested = true;
        else if (strcmp(val, "safe") == 0)
            cfg->nested = false;
        else
            report_error(p, line, "lock değeri safe veya nested olmalı", val);
    } else if (strcmp(s, "recover") == 0) {
        if (strcmp(val, "on") == 0)
            cfg->recover = true;
        else if (strcmp(val, "off") == 0)
            cfg->recover = false;
        else
            report_error(p, line, "recover değeri on veya off olmalı", val);
    } else if (strcmp(s, "hold") == 0) {
        if (!parse_long(val, 0, 10000, &cfg->hold_ms))
            report_error(p, line, "hold değeri 0-10000 ms olmalı", val);
    } else if (strcmp(s, "detect") == 0) {
        if (!parse_long(val, 5, 10000, &cfg->detect_ms))
            report_error(p, line, "detect değeri 5-10000 ms olmalı", val);
    } else {
        /* Bilinen bir ayar değilse iş parçacığı süresidir. */
        long ms;
        if (!is_valid_name(s)) {
            report_error(p, line, "geçersiz isim", *s ? s : "(boş)");
        } else if (!parse_long(val, 0, 3600000, &ms)) {
            report_error(p, line, "süre 0-3600000 ms arasında bir tamsayı olmalı", val);
        } else if (p->timing_count == MAX_WORKERS) {
            report_error(p, line, "çok fazla süre satırı", s);
        } else {
            for (int i = 0; i < p->timing_count; i++)
                if (strcmp(p->timings[i].name, s) == 0) {
                    report_error(p, line, "süre iki kez verildi", s);
                    return;
                }
            raw_timing_t *t = &p->timings[p->timing_count++];
            strcpy(t->name, s);
            t->ms = ms;
            t->line = line;
            t->used = false;
        }
    }
}

static void parse_line(parser_t *p, char *s, int line)
{
    clean_line(s);
    if (*s == '\0')
        return; /* Boş veya yalnızca açıklama */
    if (strchr(s, '>'))
        parse_link(p, s, line);
    else if (strchr(s, '['))
        parse_buffer(p, s, line);
    else if (strchr(s, ':'))
        parse_setting(p, s, line);
    else
        report_error(p, line, "anlaşılamayan satır", s);
}

/* Bir bağlantıyı iş parçacığına dönüştürür. İsimlerden hangisinin tampon
 * olduğuna bakarak üretici mi tüketici mi olduğuna karar verir. */
static void resolve_link(parser_t *p, const raw_link_t *link)
{
    config_t *cfg = p->cfg;
    int first = find_buffer(cfg, link->part[0]);
    int second = find_buffer(cfg, link->part[1]);
    const char *name;
    worker_config_t w = { .in = NO_BUFFER, .out = NO_BUFFER };

    if (link->part_count == 2 && first == NO_BUFFER && second != NO_BUFFER) {
        w.type = WORKER_PRODUCER; /* P1>A */
        w.out = second;
        name = link->part[0];
    } else if (first != NO_BUFFER && second == NO_BUFFER && link->part_count >= 2) {
        w.type = WORKER_CONSUMER; /* A>C1 veya B>C3>A */
        w.in = first;
        name = link->part[1];
        if (link->part_count == 3) {
            w.out = find_buffer(cfg, link->part[2]);
            if (w.out == NO_BUFFER) {
                report_error(p, link->line, "tanımsız çıktı tamponu", link->part[2]);
                return;
            }
            if (w.out == w.in) {
                report_error(p, link->line, "girdi ve çıktı tamponu aynı olamaz", link->part[2]);
                return;
            }
        }
    } else {
        report_error(p, link->line, "bağlantı P>A, A>C veya A>C>B biçiminde olmalı ve tampon tanımlı olmalı",
                     link->part[0]);
        return;
    }

    for (int i = 0; i < cfg->worker_count; i++)
        if (strcmp(cfg->workers[i].name, name) == 0) {
            report_error(p, link->line, "iş parçacığı iki kez tanımlandı", name);
            return;
        }

    strcpy(w.name, name);
    w.period_ms = -1; /* Süresi henüz bilinmiyor */
    for (int i = 0; i < p->timing_count; i++)
        if (strcmp(p->timings[i].name, name) == 0) {
            w.period_ms = p->timings[i].ms;
            p->timings[i].used = true;
        }
    if (w.period_ms < 0) {
        fprintf(stderr, "UYARI: %s: %s için süre verilmemiş, %d ms kullanılacak\n",
                p->path, name, DEFAULT_PERIOD_MS);
        w.period_ms = DEFAULT_PERIOD_MS;
    }
    cfg->workers[cfg->worker_count++] = w;
}

/* Tüm satırlar okunduktan sonra yapılan genel denetimler. */
static void validate(parser_t *p)
{
    config_t *cfg = p->cfg;
    if (!p->has_duration)
        report_error(p, 0, "çalışma süresi eksik", "(örnek: t:20)");
    if (cfg->buffer_count == 0)
        report_error(p, 0, "en az bir tampon tanımlanmalı", "(örnek: A[10])");
    if (cfg->worker_count < MIN_WORKERS)
        report_error(p, 0, "en az 3 iş parçacığı", "tanımlanmalı");
    for (int i = 0; i < p->timing_count; i++)
        if (!p->timings[i].used)
            report_error(p, p->timings[i].line, "bağlantısı olmayan iş parçacığına süre verilmiş",
                         p->timings[i].name);

    /* Tek yönlü tamponlar hata değildir ama işçiler sonsuza dek bekleyebilir. */
    for (int b = 0; b < cfg->buffer_count; b++) {
        bool written = false, read = false;
        for (int i = 0; i < cfg->worker_count; i++) {
            written |= cfg->workers[i].out == b;
            read |= cfg->workers[i].in == b;
        }
        if (written != read)
            fprintf(stderr, "UYARI: %s: %s tamponunun %s yok\n", p->path,
                    cfg->buffers[b].name, written ? "tüketicisi" : "üreticisi");
    }
}

bool config_load(const char *path, config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->recover = true;
    cfg->hold_ms = 1;
    cfg->detect_ms = 50;

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "HATA: yapılandırma dosyası açılamadı: %s\n", path);
        return false;
    }
    parser_t p = { .path = path, .cfg = cfg };
    char buf[MAX_LINE];
    int line = 0;
    while (fgets(buf, sizeof buf, f)) {
        line++;
        if (!strchr(buf, '\n') && !feof(f)) {
            report_error(&p, line, "satır çok uzun", "en fazla 510 karakter");
            break;
        }
        char *s = buf;
        /* Windows Not Defteri'nin eklediği UTF-8 işaretini (BOM) atla. */
        if (line == 1 && strncmp(s, "\xEF\xBB\xBF", 3) == 0)
            s += 3;
        parse_line(&p, s, line);
    }
    fclose(f);

    for (int i = 0; i < p.link_count; i++)
        resolve_link(&p, &p.links[i]);
    if (p.errors == 0)
        validate(&p);
    return p.errors == 0;
}
