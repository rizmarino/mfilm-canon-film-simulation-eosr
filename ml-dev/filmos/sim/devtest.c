/* devtest: develops CR2 files the way the camera does, on a PC.
 *
 *   ./out/devtest [-f film] [-r frame.u16] in.CR2 out.FOP [out.ppm]
 *   ./out/devtest -S in.CR2 dir    the shelf's samples: in.CR2 with every film, dir/Fnnn.BMP
 *
 * -r checks the RAW decoder against the samples mkcr2 wrote (--raw);
 * out.ppm is the print as the screen would show it.
 * FOS_SIZE=1|2 the bigger print as the JPEG (FOS_JPEG), FOS_ZOOM its zoom
 * file, FOS_STAMP=1 the date on it, FOS_MEM_KB a camera short of memory.
 * FOS_DUMP_LIN=file the picture before the scanner and the film, scene-linear
 * sRGB (colourtest.py compares it with LibRaw's).
 * FOS_LUT_DIR=dir the films' tables, as the card's ML/DARKROOM has them
 * (tools/gentables.py makes them). Without a table the frame fails, as on the
 * camera. FOS_MIX=1 instead mixes the film's table from its look in memory,
 * for a test that needs a print and not that film's real colour.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../fos.h"
#include "../fos_dev.h"

int fos_port_ms()
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int) (t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
/* FOS_MEM_KB: a camera with that much memory to give at a time, to see the
 * darkroom make the print size it has room for */
#ifdef __APPLE__
#include <malloc/malloc.h>
#define malloc_usable_size malloc_size
#else
#include <malloc.h>
#endif
static long mem_used;
void *fos_port_alloc(int size)
{
    const char *lim = getenv("FOS_MEM_KB");
    if (lim && mem_used + size > atol(lim) * 1024) return 0;
    void *p = malloc(size);
    if (p) mem_used += (long) malloc_usable_size(p);
    return p;
}
int fos_port_dev_cap() { return 0; }
void fos_port_log(const char *msg) { fprintf(stderr, "%s\n", msg); }
void fos_port_free(void *p) { if (p) mem_used -= (long) malloc_usable_size(p); free(p); }

/* the decoder's samples, to compare with mkcr2's */
static uint16_t *raw;
static int raw_w, raw_h;
static long bad, seen;

void fos_dev_test_sample(int x, int y, int v)
{
    seen++;
    if (!raw) return;
    if (x >= raw_w || y >= raw_h || raw[(long) y * raw_w + x] != v)
    {
        if (bad++ < 5) fprintf(stderr, "sample %d,%d: %d, expected %d\n", x, y, v,
                               x < raw_w && y < raw_h ? raw[(long) y * raw_w + x] : -1);
    }
}

/* FOS_HWDEC: a stand-in for Canon's decoder (the camera's fos_port_ljpeg), serving the -r frame's
 * samples in the picture's order, or x4 with FOS_HWDEC=4: the darkroom's check must find them all
 * there and none in the JPEG's own order on a sliced frame */
static int hw_decode(const char *path, int off, int len, int w, int h, int bpp, int *read_ms, int *dec_ms)
{
    (void) path; (void) off; (void) len; (void) bpp;
    if (!getenv("FOS_HWDEC") || !raw || w != raw_w || h != raw_h) return -1;
    *read_ms = 1; *dec_ms = 2;
    return 0;
}
static int hw_px(int i)
{
    if (!raw || i < 0 || i >= raw_w * raw_h) return -1;
    return raw[i] * atoi(getenv("FOS_HWDEC"));
}
static void hw_release(void) { }
static const struct fos_hwdec hw_standin = { hw_decode, hw_px, hw_release };

/* FOS_CRXHW=1: a stand-in for Canon's CRX decoder (the EOS R's, filmroll.c): the whole track decoded at
 * once (with fos_crx) into a frame in Canon's MEM1 packing, 14 bits a sample, and served row by row through
 * fos_dev_unpack14 as the camera serves Canon's. The print must come out as from the darkroom's own decoder.
 * The small raw (1624 x 1080): pitch 1624 samples, decoded straight from the file. The full raw (eosr.35,
 * Medium / Large / Full prints): as on the camera, the track's sample is read into memory of the darkroom's
 * (fos_port_alloc, so FOS_MEM_KB counts it: no room = refused, the darkroom decodes it itself) and let go as
 * soon as it is decoded; the frame goes into memory of its own (the camera's is Canon's develop buffer, not
 * the darkroom's) at Canon's pitch, 6896 samples, and each row is copied out a 32-bit word at a time into a
 * row buffer before it is unpacked. FOS_CRXHW=no: it refuses, and the darkroom decodes the track itself;
 * FOS_CRXHW=small: the small raw only.
 * eosr.36: FOS_PIECE_KB=n, the biggest contiguous piece of the camera's shoot memory (32768 on the R; unset: no
 * limit): a sample that doesn't fit one (with the camera's 12 KB of CMP1 and alignment) goes, as on the camera,
 * into Canon's decode memory DecMem1 instead (memory of its own here, not the darkroom's: FOS_MEM_KB doesn't count
 * it), up to its 55,050,240 B; FOS_DECMEM1=no: DecMem1 refuses, and the darkroom decodes the track itself. */
#include "../fos_crx.h"
static uint8_t *crxhw_frame;
static uint32_t *crxhw_rowbuf;
static int crxhw_w, crxhw_h, crxhw_pitch, crxhw_full;
static const uint8_t *crxhw_smp;
static unsigned crxhw_smp_off, crxhw_smp_len;
static int crxhw_rd(void *ctx, unsigned off, void *buf, int n)
{
    if (fseek(ctx, (long) off, SEEK_SET)) return 0;
    return (int) fread(buf, 1, (size_t) n, ctx);
}
/* the full raw's reads, from the sample in memory */
static int crxhw_rd_mem(void *ctx, unsigned off, void *buf, int n)
{
    (void) ctx;
    if (off < crxhw_smp_off || off - crxhw_smp_off >= crxhw_smp_len) return 0;
    unsigned k = crxhw_smp_len - (off - crxhw_smp_off);
    if ((unsigned) n < k) k = (unsigned) n;
    memcpy(buf, crxhw_smp + (off - crxhw_smp_off), k);
    return (int) k;
}
/* a row into MEM1 packing: a bitstream from the lowest bit of the first byte up */
static void crxhw_pack(uint8_t *o, const uint16_t *row, int w)
{
    uint64_t acc = 0;
    int bits = 0;
    for (int x = 0; x < w; x++)
    {
        acc |= (uint64_t) (row[x] & 0x3FFF) << bits;
        bits += 14;
        while (bits >= 8) { *o++ = (uint8_t) acc; acc >>= 8; bits -= 8; }
    }
    if (bits) *o = (uint8_t) acc;
}
static int crxhw_dm;                        /* the sample is in the DecMem1 stand-in */
static void crxhw_smp_free(uint8_t *smp)
{
    if (crxhw_dm) { free(smp); fos_port_log("crxhw: DecMem1 given back (stand-in)"); }
    else fos_port_free(smp);
    crxhw_dm = 0;
}
static int crxhw_decode(void *f, unsigned off, unsigned len, const uint8_t *cmp1, int cmp1_len, int w, int h,
                        int *read_ms, int *dec_us, char *why, int why_size)
{
    const char *mode = getenv("FOS_CRXHW");
    if (!strcmp(mode, "no")) { snprintf(why, why_size, "the stand-in refuses (FOS_CRXHW=no)"); return -1; }
    const int small = w == 1624 && h == 1080;
    if (!small && !strcmp(mode, "small")) { snprintf(why, why_size, "the stand-in does the small raw only"); return -1; }
    if (crxhw_frame) { snprintf(why, why_size, "still holding a frame"); return -1; }
    const char *err = 0;
    int cw = 0, ch = 0;
    uint8_t *smp = 0;
    struct fos_crx *c;
    if (small) c = fos_crx_open(cmp1, cmp1_len, off, len, crxhw_rd, f, &cw, &ch, &err);
    else
    {
        const char *pk = getenv("FOS_PIECE_KB"), *dm = getenv("FOS_DECMEM1");
        const unsigned slen = (len + 4095) & ~4095u;
        if (pk && atoi(pk) > 0 && (slen + 4096 + 8192) / 1024 > (unsigned) atoi(pk))
        {
            /* no piece of shoot memory holds it: DecMem1 */
            if (dm && !strcmp(dm, "no"))
            { snprintf(why, why_size, "no %d KB for the sample; DecMem1: the stand-in refuses (FOS_DECMEM1=no)", (int) (slen >> 10)); return -1; }
            if (slen + 4096 > 0x3480000u)
            { snprintf(why, why_size, "no %d KB for the sample; DecMem1: map +3480000", (int) (slen >> 10)); return -1; }
            smp = malloc(slen + 4096);
            crxhw_dm = 1;
            char m[96];
            snprintf(m, sizeof(m), "crxhw: full raw: sample %u B to DecMem1 (stand-in); reading", len);
            fos_port_log(m);
        }
        else smp = fos_port_alloc((int) len);
        if (!smp) { snprintf(why, why_size, "no %d KB for the sample", (int) (len >> 10)); return -1; }
        if (fseek(f, (long) off, SEEK_SET) || fread(smp, 1, len, f) != len)
        { crxhw_smp_free(smp); snprintf(why, why_size, "read"); return -1; }
        crxhw_smp = smp; crxhw_smp_off = off; crxhw_smp_len = len;
        c = fos_crx_open(cmp1, cmp1_len, off, len, crxhw_rd_mem, 0, &cw, &ch, &err);
    }
    if (!c || cw != w || ch != h)
    {
        snprintf(why, why_size, "%s", err ? err : "size");
        if (c) fos_crx_close(c);
        crxhw_smp_free(smp); crxhw_smp = 0;
        return -1;
    }
    crxhw_w = w; crxhw_h = h; crxhw_full = !small;
    crxhw_pitch = (small ? w : (w + 15) / 16 * 16) * 14 / 8;       /* Canon's pitches: 1624, 6896 samples */
    crxhw_frame = calloc((size_t) crxhw_pitch * h + 8, 1);
    uint16_t *row = malloc((size_t) w * 2);
    why[0] = 0;
    for (int y = 0; y < h; y++)
    {
        if (fos_crx_row(c, row) < 0) { snprintf(why, why_size, "row %d", y); break; }
        crxhw_pack(crxhw_frame + (size_t) y * crxhw_pitch, row, w);
    }
    free(row);
    fos_crx_close(c);
    crxhw_smp_free(smp); crxhw_smp = 0;         /* the sample goes once it is decoded, as on the camera */
    if (!small) crxhw_rowbuf = malloc((size_t) crxhw_pitch);
    *read_ms = 1; *dec_us = 2;
    if (why[0]) { free(crxhw_frame); crxhw_frame = 0; free(crxhw_rowbuf); crxhw_rowbuf = 0; return -1; }
    return 0;
}
static int crxhw_row(int y, uint16_t *out)
{
    if (!crxhw_frame || y < 0 || y >= crxhw_h) return -1;
    const uint8_t *src = crxhw_frame + (size_t) y * crxhw_pitch;
    if (crxhw_full)
    {
        /* the camera's way out of Canon's buffer: 32-bit words into a row buffer, then unpacked */
        for (int i = 0; i < crxhw_pitch / 4; i++) memcpy(crxhw_rowbuf + i, src + 4 * i, 4);
        src = (const uint8_t *) crxhw_rowbuf;
    }
    fos_dev_unpack14(src, out, crxhw_w);
    return 0;
}
static void crxhw_release(void)
{
    free(crxhw_frame); crxhw_frame = 0;
    free(crxhw_rowbuf); crxhw_rowbuf = 0;
}
static const struct fos_crxhw crxhw_standin = { crxhw_decode, crxhw_row, crxhw_release };

static int load_u16(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 0; }
    /* mkcr2 --raw: just the samples, of the full or the --small sensor */
    fseek(f, 0, SEEK_END);
    long n = ftell(f) / 2;
    fseek(f, 0, SEEK_SET);
    if (n == 5280L * 3528) { raw_w = 5280; raw_h = 3528; }
    else if (n == 2640L * 1764) { raw_w = 2640; raw_h = 1764; }
    else if (n == 1320L * 882) { raw_w = 1320; raw_h = 882; }
    else
    {
        /* mkcr2 --sensor: the other cameras' sensors (LibRaw's identify.cpp) */
        static const int other[][2] = { { 5568, 3708 }, { 5920, 3950 }, { 5792, 3804 }, { 5344, 3516 },
                                        { 5360, 3516 }, { 4832, 3204 }, { 4832, 3228 }, { 4352, 2874 } };
        for (unsigned i = 0; i < sizeof(other) / sizeof(other[0]); i++)
            if (n == (long) other[i][0] * other[i][1]) { raw_w = other[i][0]; raw_h = other[i][1]; }
    }
    if (!raw_w) { fprintf(stderr, "%s: unknown size\n", path); fclose(f); return 0; }
    raw = malloc((size_t) n * 2);
    size_t got = fread(raw, 2, (size_t) n, f);
    fclose(f);
    return got == (size_t) n;
}

static int film_index(const char *key)
{
    for (int i = 0; i < fos_nfilms; i++)
        if (!strcmp(fos_films[i].key, key)) return i;
    fprintf(stderr, "no film %s\n", key);
    exit(2);
}

void sim_films();             /* films.c */

int main(int argc, char **argv)
{
    sim_films();
    int film = 0, a = 1;
    const char *rawpath = 0;
    if (argc == 3 && !strcmp(argv[1], "-T"))
    {
        /* -T dir: every film's table into dir, as the camera keeps them */
        fos_dev_cache(argv[2]);
        for (int i = 0; i < fos_nfilms; i++)
            if (!fos_dev_table(i)) return 1;
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "-S"))
    {
        /* FOS_LUT_DIR: the tables the camera will use (made with -T, then baked from LUTs) */
        if (getenv("FOS_LUT_DIR")) fos_dev_cache(getenv("FOS_LUT_DIR"));
        for (int i = 0; i < fos_nfilms; i++)
        {
            char out[512];
            snprintf(out, sizeof(out), "%s/F%03d.BMP", argv[3], i);
            struct fos_dev *d = fos_dev_start(argv[2], out, i, 1, "", "");
            int p;
            while ((p = fos_dev_step(d, 40)) >= 0 && p < 1000) {}
            if (p < 0) { fprintf(stderr, "%s, %s: %s\n", argv[2], fos_films[i].key, fos_dev_error(d)); fos_dev_free(d); return 1; }
            fos_dev_free(d);
        }
        return 0;
    }
    for (; a < argc && argv[a][0] == '-'; a += 2)
    {
        if (a + 1 >= argc) break;
        if (!strcmp(argv[a], "-f")) film = film_index(argv[a + 1]);
        else if (!strcmp(argv[a], "-r")) rawpath = argv[a + 1];
    }
    if (argc - a < 2) { fprintf(stderr, "usage: devtest [-f film] [-r frame.u16] in.CR2 out.FOP [out.ppm]\n"
                                        "       devtest -T dir    (the films' tables)\n"
                                        "       devtest -S in.CR2 dir    (the shelf's samples)\n"); return 2; }
    if (rawpath && !load_u16(rawpath)) return 1;

    /* FOS_LUT_DIR: the film tables are there, as on the camera's card; FOS_MIX: mixed here instead */
    if (getenv("FOS_LUT_DIR")) fos_dev_cache(getenv("FOS_LUT_DIR"));
    if (getenv("FOS_MIX")) { fos_dev_cache(""); fos_dev_table(film); }
    if (getenv("FOS_HWDEC")) fos_dev_hwdec(&hw_standin);
    if (getenv("FOS_CRXHW")) fos_dev_crxhw(&crxhw_standin);
    int t0 = fos_port_ms(), steps = 0, p = 0;
    struct fos_dev *d = fos_dev_start(argv[a], argv[a + 1], film, 1, "2026-10-22 17:45", "2.8");
    /* FOS_JPEG: the full-colour frame as a JPEG too, as the camera writes it to DCIM */
    if (getenv("FOS_JPEG")) fos_dev_jpeg(d, getenv("FOS_JPEG"));
    /* FOS_SIZE=1|2: the bigger print (M, L) as the JPEG, FOS_ZOOM: its zoom file; FOS_STAMP=1: the date on it */
    if (getenv("FOS_SIZE")) fos_dev_big(d, atoi(getenv("FOS_SIZE")), getenv("FOS_ZOOM"));
    if (getenv("FOS_STAMP")) fos_dev_stamp(d, 1);
    /* FOS_STOP_AT=n: stopped after n steps, as the darkroom stopped part way (a half-press, Menu):
     * what it leaves on the card is the test */
    int stop_at = getenv("FOS_STOP_AT") ? atoi(getenv("FOS_STOP_AT")) : 0;
    while ((p = fos_dev_step(d, 40)) >= 0 && p < 1000)
        if (++steps == stop_at) { printf("%s: stopped after %d steps\n", argv[a], steps); fos_dev_free(d); return 3; }
    if (p < 0) { fprintf(stderr, "%s: %s\n", argv[a], fos_dev_error(d)); fos_dev_free(d); return 1; }
    printf("%s: %d ms, %d steps\n", argv[a], fos_port_ms() - t0, steps);
    fos_dev_free(d);
    if (rawpath)
    {
        printf("decoder: %ld samples, %ld wrong (of %ld)\n", seen, bad, (long) raw_w * raw_h);
        if (bad || seen != (long) raw_w * raw_h) return 1;
    }

    if (argc - a >= 3)
    {
        struct fos_print pr;
        if (!fos_print_load(argv[a + 1], &pr)) { fprintf(stderr, "can't load the print\n"); return 1; }
        FILE *f = fopen(argv[a + 2], "wb");
        fprintf(f, "P6\n%d %d\n255\n", FOS_PRINT_W, FOS_PRINT_H);
        for (int i = 0; i < FOS_PRINT_W * FOS_PRINT_H; i++)
        {
            int k = pr.px[i];
            uint8_t black[3] = { 0, 0, 0 };
            fwrite(k >= 1 && k <= FOS_PRINT_COLOURS ? pr.pal[k - 1] : black, 1, 3, f);
        }
        fclose(f);
        fos_print_free(&pr);
    }
    return 0;
}
