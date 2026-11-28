/* crxtest: host test of fos_crx.c against LibRaw's decoder output.
 *
 * Build (from this directory, the repo's filmos/sim; T = any scratch dir):
 *   cc -std=c99 -O2 -Wall -Wextra -I.. -o $T/crxtest crxtest.c ../fos_crx.c
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I.. \
 *      -o $T/crxtest-san crxtest.c ../fos_crx.c
 *
 * Run: crxtest [-R] FILE.CR3 CMP1 OFF LEN REF.U16 [CMP1 OFF LEN REF.U16 ...]
 *   CMP1 / REF.U16: ~/ml/tests/crx_host/crx_extract.py's trakN.cmp1, and what
 *   ~/ml/tests/crx_host/crxdec trakN.cmp1 trakN.sample REF.U16 writes
 *   OFF LEN: the sample's file offset and size crx_extract.py prints
 *   ("trak2: sample 25911440 bytes at 0x2810ac" -> 0x2810ac 25911440)
 * Every decoded sample is compared with REF.U16; a mismatch exits 1.
 * -R: robustness instead (run the sanitizer build): truncated data_len, a short
 *   file, flipped bytes in the mdat header, in the bitstream and in cmp1, and
 *   random cmp1s. Any outcome except a crash or sanitizer report passes.
 *
 * A whole-corpus run (see crxall.sh logic): for each CR3, crx_extract.py FILE DIR,
 * crxdec DIR/trakN.cmp1 DIR/trakN.sample DIR/trakN.u16, then crxtest as above.
 */
#define _POSIX_C_SOURCE 199309L
#include "fos_crx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- fos_port_alloc stand-ins over malloc that count bytes and the peak ---- */
static long g_cur, g_peak, g_count;
static int g_w, g_h;   /* of the last frame opened */

void *fos_port_alloc(int size)
{
    long *p = (long *)malloc(sizeof(long) * 2 + (size_t)size);   /* 16 byte header keeps alignment */
    if (!p) return NULL;
    p[0] = size;
    g_cur += size;
    g_count++;
    if (g_cur > g_peak) g_peak = g_cur;
    return p + 2;
}

void fos_port_free(void *q)
{
    long *p;
    if (!q) return;
    p = (long *)q - 2;
    g_cur -= p[0];
    g_count--;
    free(p);
}

/* ---- the "file" ---- */
struct file
{
    uint8_t *d;
    unsigned size;
    unsigned limit;     /* reads past this fail (a short file) */
    int maxread;        /* biggest single read asked for */
    long reads;
};

static int rd(void *ctx, unsigned off, void *buf, int n)
{
    struct file *f = (struct file *)ctx;
    f->reads++;
    if (n > f->maxread) f->maxread = n;
    if (n < 0 || off > f->limit || (unsigned)n > f->limit - off) return 0;
    memcpy(buf, f->d + off, (size_t)n);
    return n;
}

static uint8_t *slurp(const char *path, unsigned *size)
{
    FILE *fp = fopen(path, "rb");
    uint8_t *d;
    long n;
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    d = (uint8_t *)malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, fp) != (size_t)n)
    {
        free(d);
        d = NULL;
    }
    fclose(fp);
    *size = (unsigned)n;
    return d;
}

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* decode up to maxrows rows; ref may be NULL. Returns rows decoded, <0 if open failed */
static int run(struct file *f, const uint8_t *cmp1, int cmp1_len, unsigned off, unsigned len, const uint16_t *ref,
               int maxrows, long *mism, long *first_r, long *first_c, double *ms, long *peak, const char **err)
{
    int w = 0, h = 0, y, rows = 0;
    struct fos_crx *c;
    uint16_t *row;
    double t0;

    g_peak = g_cur = 0;
    *mism = 0;
    *first_r = *first_c = -1;
    c = fos_crx_open(cmp1, cmp1_len, off, len, rd, f, &w, &h, err);
    if (!c)
    {
        if (g_cur != 0 || g_count != 0)
        {
            printf("LEAK after failed open: %ld bytes in %ld blocks\n", g_cur, g_count);
            exit(2);
        }
        return -1;
    }
    g_w = w;
    g_h = h;
    row = (uint16_t *)malloc((size_t)w * 2);
    t0 = now_ms();
    for (y = 0; y < h && y < maxrows; y++)
    {
        if (fos_crx_row(c, row) < 0)
        {
            *err = "row error";
            break;
        }
        rows++;
        if (ref)
        {
            const uint16_t *r = ref + (size_t)y * (size_t)w;
            int x;
            for (x = 0; x < w; x++)
                if (row[x] != r[x])
                {
                    if (!*mism)
                    {
                        *first_r = y;
                        *first_c = x;
                    }
                    (*mism)++;
                }
        }
    }
    *ms = now_ms() - t0;
    *peak = g_peak;
    if (rows == h && fos_crx_row(c, row) >= 0)
    {
        printf("row beyond the frame did not fail\n");
        exit(2);
    }
    free(row);
    fos_crx_close(c);
    if (g_cur != 0 || g_count != 0)
    {
        printf("LEAK after close: %ld bytes in %ld blocks\n", g_cur, g_count);
        exit(2);
    }
    return rows;
}

static unsigned long rng_s = 88172645463325252UL;
static unsigned rnd(void)
{
    rng_s ^= rng_s << 13;
    rng_s ^= rng_s >> 7;
    rng_s ^= rng_s << 17;
    return (unsigned)(rng_s >> 16);
}

static int robust(struct file *f, uint8_t *cmp1, int cmp1_len, unsigned off, unsigned len)
{
    int w = 0, h = 0, i, ok = 0, bad = 0, fullok = 0;
    long mism, fr, fc, peak;
    double ms;
    const char *err = NULL;
    uint8_t save;
    unsigned hdr = ((unsigned)cmp1[28] << 24) | (cmp1[29] << 16) | (cmp1[30] << 8) | cmp1[31];

    (void)w;
    (void)h;
    /* 1. data_len cut to half */
    err = NULL;
    i = run(f, cmp1, cmp1_len, off, len / 2, NULL, 1 << 30, &mism, &fr, &fc, &ms, &peak, &err);
    printf("  truncated data_len: %s (rows %d)\n", err ? err : "ok", i);
    /* 2. the file itself ends half way, data_len still says all of it */
    f->limit = off + len / 2;
    err = NULL;
    i = run(f, cmp1, cmp1_len, off, len, NULL, 1 << 30, &mism, &fr, &fc, &ms, &peak, &err);
    printf("  short file: %s (rows %d)\n", err ? err : "ok", i);
    f->limit = off + len - len / 16;   /* fails deep into the decode, on a refill */
    err = NULL;
    i = run(f, cmp1, cmp1_len, off, len, NULL, 1 << 30, &mism, &fr, &fc, &ms, &peak, &err);
    printf("  file ends 1/16 early: %s (rows %d)\n", err ? err : "ok", i);
    f->limit = f->size;
    /* 3. every byte of the mdat header flipped, a few rows each */
    for (i = 0; i < (int)hdr; i++)
    {
        int k;
        for (k = 0; k < 2; k++)
        {
            uint8_t m = k ? (uint8_t)(1u << (rnd() & 7)) : 0xFF;
            const char *e = NULL;
            f->d[off + i] ^= m;
            if (run(f, cmp1, cmp1_len, off, len, NULL, 24, &mism, &fr, &fc, &ms, &peak, &e) < 0) bad++;
            else ok++;
            f->d[off + i] ^= m;
        }
    }
    printf("  mdat header byte flips: %d rejected at open, %d opened (decoded 24 rows without a crash)\n", bad, ok);
    /* 4. random flips in the bitstream, a full decode of about 600 rows each */
    ok = bad = 0;
    for (i = 0; i < 40; i++)
    {
        unsigned p = off + hdr + rnd() % (len - hdr);
        const char *e = NULL;
        uint8_t m = (uint8_t)(1u << (rnd() & 7));
        f->d[p] ^= m;
        if (run(f, cmp1, cmp1_len, off, len, NULL, 600, &mism, &fr, &fc, &ms, &peak, &e) < 0) bad++;
        else if (e) bad++;
        else fullok++;
        f->d[p] ^= m;
    }
    printf("  bitstream bit flips: %d decoded 600 rows, %d ended in an error\n", fullok, bad);
    /* 5. cmp1 bytes flipped, and random cmp1s */
    ok = bad = 0;
    for (i = 0; i < cmp1_len; i++)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            const char *e = NULL;
            save = cmp1[i];
            cmp1[i] = k == 0 ? (uint8_t)~save : (uint8_t)rnd();
            if (run(f, cmp1, cmp1_len, off, len, NULL, 16, &mism, &fr, &fc, &ms, &peak, &e) < 0) bad++;
            else ok++;
            cmp1[i] = save;
        }
    }
    printf("  cmp1 byte changes: %d rejected, %d opened\n", bad, ok);
    ok = bad = 0;
    for (i = 0; i < 300; i++)
    {
        uint8_t g[52];
        int k;
        const char *e = NULL;
        for (k = 0; k < 52; k++) g[k] = (uint8_t)rnd();
        if (i & 1) memcpy(g, cmp1, 28);       /* a believable start, garbage after */
        if (run(f, g, 52, off, len, NULL, 16, &mism, &fr, &fc, &ms, &peak, &e) < 0) bad++;
        else ok++;
    }
    printf("  garbage cmp1: %d rejected, %d opened\n", bad, ok);
    {
        const char *e = NULL;
        printf("  cmp1_len 0/10/35: %d %d %d\n", run(f, cmp1, 0, off, len, NULL, 1, &mism, &fr, &fc, &ms, &peak, &e),
               run(f, cmp1, 10, off, len, NULL, 1, &mism, &fr, &fc, &ms, &peak, &e),
               run(f, cmp1, 35, off, len, NULL, 1, &mism, &fr, &fc, &ms, &peak, &e));
        printf("  data_len 0 / hdr-1: %d %d\n", run(f, cmp1, cmp1_len, off, 0, NULL, 1, &mism, &fr, &fc, &ms, &peak, &e),
               run(f, cmp1, cmp1_len, off, hdr - 1, NULL, 1, &mism, &fr, &fc, &ms, &peak, &e));
    }
    return 0;
}

int main(int argc, char **argv)
{
    int a = 1, robustmode = 0, fail = 0;
    struct file f;

    if (argc > 1 && !strcmp(argv[1], "-R"))
    {
        robustmode = 1;
        a++;
    }
    if (argc - a < 5 || (argc - a - 1) % 4)
    {
        fprintf(stderr, "usage: crxtest [-R] FILE.CR3 CMP1 OFF LEN REF.U16 [CMP1 OFF LEN REF.U16 ...]\n");
        return 2;
    }
    memset(&f, 0, sizeof(f));
    f.d = slurp(argv[a], &f.size);
    f.limit = f.size;
    if (!f.d)
    {
        fprintf(stderr, "cannot read %s\n", argv[a]);
        return 2;
    }
    for (a++; a + 3 < argc; a += 4)
    {
        unsigned cn = 0, rn = 0;
        uint8_t *cmp1 = slurp(argv[a], &cn);
        unsigned off = (unsigned)strtoul(argv[a + 1], NULL, 0), len = (unsigned)strtoul(argv[a + 2], NULL, 0);
        uint16_t *ref = (uint16_t *)slurp(argv[a + 3], &rn);
        long mism, fr, fc, peak;
        double ms;
        const char *err = NULL;
        int rows;

        if (!cmp1 || !ref)
        {
            free(cmp1);
            free(ref);
            free(f.d);
            fprintf(stderr, "cannot read %s or %s\n", argv[a], argv[a + 3]);
            return 2;
        }
        if (robustmode)
        {
            printf("%s %s\n", argv[1 + robustmode], argv[a]);
            robust(&f, cmp1, (int)cn, off, len);
        }
        else
        {
            rows = run(&f, cmp1, (int)cn, off, len, ref, 1 << 30, &mism, &fr, &fc, &ms, &peak, &err);
            if (rows < 0)
            {
                printf("%s: open failed: %s\n", argv[a], err);
                fail = 1;
            }
            else
            {
                int w = g_w;
                printf("%s: %dx%d rows %d ref %u bytes | mismatches %ld first (row %ld, col %ld) | %.1f ms | peak heap %ld"
                       " | max read %d | %ld reads%s\n",
                       argv[a], w, g_h, rows, rn, mism, fr, fc, ms, peak, f.maxread, f.reads,
                       err ? " | ERROR" : "");
                if (mism || err || rn != (unsigned)w * 2u * (unsigned)g_h) fail = 1;
            }
        }
        free(cmp1);
        free(ref);
    }
    free(f.d);
    return fail;
}
