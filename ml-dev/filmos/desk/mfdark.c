/* mfdark: M-Film's darkroom on a computer.
 *
 * Develops the rolls on an M-Film card (or a copy of one) with the camera's own darkroom code
 * (fos_dev.c), so a print looks as the camera's does: CR2 and CR3, the film's colour tables from
 * the card's ML/DARKROOM, its glow and its grain. On top of the camera's three sizes it makes Full,
 * every pixel of the sensor (FOS_SIZE_F, demosaiced). It only reads the card: the prints go to a
 * folder of their own, a roll's folder each, with a contact sheet and the roll's log beside them.
 *
 *   mfdark [options] CARD            CARD: the card's root (it holds DCIM, and ML/ for the tables)
 *     -l             list the rolls and stop
 *     -r N           develop roll N (more than once for more; default every roll)
 *     -n N           only frame N of those rolls (more than once for more; default every frame)
 *     -s SIZE        small | medium | large | full (default full)
 *     -f FILM        develop as this film instead of the roll's (a key: portra400, velvia50, ...)
 *     -o DIR         where the prints go (default "M-Film prints")
 *     -t DIR         the colour tables (default CARD/ML/DARKROOM)
 *     -m FILE        the films beyond the built-in ones (default CARD/ML/data/FOSFILMS.BIN)
 *     -j N           frames developed at once (default: what the cores and memory allow)
 *     -d             the date on each print, as the camera's Date stamp setting
 *     -F             develop frames again whose JPEG is already there
 *     -v             the darkroom's own log on stderr as well
 *     --worker       for a program driving mfdark (the GUI): stdout is JSON lines, one event a
 *                    line (the rolls with -l; progress, stage, the latent image and errors while
 *                    developing), see WORKER.md. The prints are the same files, byte for byte.
 *     --list-json    the rolls as --worker -l gives them, in one JSON document (WORKER.md)
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>
#include <signal.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOGDI                           /* its OPAQUE isn't fos_gfx.h's */
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#else
#include <sys/wait.h>
#include <sys/sysinfo.h>
#endif
#include "../fos.h"
#include "../fos_dev.h"
#include "../fos_jpeg.h"

#ifndef MFILM_VERSION
#define MFILM_VERSION "dev"
#endif

/* ---------------------------------------------------------------- Windows (llvm-mingw / mingw-w64)
 * No fork there: a frame's process is mfdark.exe again, run with the same command line and
 * MFDARK_FRAME=roll:frame in its environment, and it develops that one frame (frame_child). No
 * signals either: --worker stops on a line "cancel" on stdin, or Ctrl+C / Ctrl+Break in a console,
 * as it does on SIGTERM / SIGINT. Paths are UTF-8 (the .exe's manifest asks for the UTF-8 code
 * page) with '/' between folders: the arguments' backslashes are turned round. */
#ifdef _WIN32
#define WIFEXITED(st) 1
#define WEXITSTATUS(st) (st)
#define WIFSIGNALED(st) 0
#define WTERMSIG(st) 0
#define mkdir(p, mode) _mkdir(p)
#define path_ncmp _strnicmp                    /* C:/ and c:/ are the same folder */

static void slashes(char *s) { for (; *s; s++) if (*s == '\\') *s = '/'; }

/* realpath: the final path (links followed), '/' between folders, none at the end; 0 when it isn't there */
static char *win_realpath(const char *path, char *out)
{
    char buf[4096];
    const char *s = buf;
    DWORD n = 0;
    HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, 0);
    if (h != INVALID_HANDLE_VALUE)
    {
        n = GetFinalPathNameByHandleA(h, buf, sizeof(buf), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        CloseHandle(h);
    }
    else if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return 0;
    if (n > 0 && n < sizeof(buf))
    {
        if (!strncmp(buf, "\\\\?\\UNC\\", 8)) { buf[6] = '\\'; s = buf + 6; }      /* \\?\UNC\srv\share: \\srv\share */
        else if (!strncmp(buf, "\\\\?\\", 4)) s = buf + 4;
    }
    else if (!_fullpath(buf, path, sizeof(buf))) return 0;
    snprintf(out, 4096, "%s", s);
    slashes(out);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    return out;
}
#define realpath win_realpath

/* scandir, from opendir / readdir */
static int (*scandir_cmp)(const struct dirent **, const struct dirent **);
static int scandir_q(const void *a, const void *b) { return scandir_cmp((const struct dirent **) a, (const struct dirent **) b); }
static int win_scandir(const char *dir, struct dirent ***list, void *filter,
                       int (*cmp)(const struct dirent **, const struct dirent **))
{
    (void) filter;
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0, cap = 16;
    struct dirent **v = malloc(cap * sizeof(*v)), *e;
    while (v && (e = readdir(d)))
    {
        if (n == cap)
        {
            struct dirent **nv = realloc(v, (cap *= 2) * sizeof(*v));
            if (!nv) break;
            v = nv;
        }
        if (!(v[n] = malloc(sizeof(*e)))) break;
        memcpy(v[n++], e, sizeof(*e));
    }
    closedir(d);
    if (!v) return -1;
    scandir_cmp = cmp;
    if (cmp) qsort(v, (size_t) n, sizeof(*v), scandir_q);
    *list = v;
    return n;
}
#define scandir win_scandir
#else
#define path_ncmp strncmp
#endif

/* ---------------------------------------------------------------- --worker: JSON lines for a GUI */

#define WORKER_PROTO 1
static int worker;                      /* --worker: every line on stdout is one JSON object (WORKER.md) */
static int cur_roll, cur_frame;         /* what this process is developing, for its events */
static int frame_child, child_quiet;    /* Windows: this is a frame's process (MFDARK_FRAME), quiet until it develops */
#ifdef _WIN32
static int child_roll, child_frame;
#endif

/* one event at a time, written with a single write(): a frame's process and mfdark's own share the
 * pipe, and a write under PIPE_BUF bytes isn't split up by another */
static char jbuf[1 << 18];
static int jlen, jover, jfirst;

static void jraw(const char *s, int n)
{
    if (jover || jlen + n > (int) sizeof(jbuf) - 4) { jover = 1; return; }
    memcpy(jbuf + jlen, s, (size_t) n);
    jlen += n;
}

/* a JSON string; bytes that aren't UTF-8 become U+FFFD, so every line parses as UTF-8 */
static void jquote(const char *s)
{
    const unsigned char *p = (const unsigned char *) (s ? s : "");
    jraw("\"", 1);
    while (*p)
    {
        unsigned c = *p;
        char e[8];
        if (c == '"' || c == '\\') { e[0] = '\\'; e[1] = (char) c; jraw(e, 2); p++; }
        else if (c == '\n') { jraw("\\n", 2); p++; }
        else if (c == '\t') { jraw("\\t", 2); p++; }
        else if (c < 0x20) { snprintf(e, sizeof(e), "\\u%04x", c); jraw(e, 6); p++; }
        else if (c < 0x80) { jraw((const char *) p, 1); p++; }
        else
        {
            int n = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0, ok = n > 0;
            for (int i = 1; ok && i < n; i++) ok = (p[i] & 0xc0) == 0x80;
            if (ok && ((c == 0xe0 && p[1] < 0xa0) || (c == 0xed && p[1] >= 0xa0) ||
                       (c == 0xf0 && p[1] < 0x90) || (c == 0xf4 && p[1] >= 0x90))) ok = 0;
            if (ok) { jraw((const char *) p, n); p += n; }
            else { jraw("\\ufffd", 6); p++; }
        }
    }
    jraw("\"", 1);
}

static void jsep(void) { if (!jfirst) jraw(",", 1); jfirst = 0; }
static void jkey(const char *k) { jsep(); jquote(k); jraw(":", 1); }
static void jstr(const char *k, const char *v) { jkey(k); if (v) jquote(v); else jraw("null", 4); }
static void jint(const char *k, long v) { char b[24]; int n = snprintf(b, sizeof(b), "%ld", v); jkey(k); jraw(b, n); }
static void jbool(const char *k, int v) { jkey(k); jraw(v ? "true" : "false", v ? 4 : 5); }
static void jsecs(const char *k, int ms) { char b[24]; int n = snprintf(b, sizeof(b), "%.1f", ms / 1000.0); jkey(k); jraw(b, n); }
static void jarr(const char *k) { jkey(k); jraw("[", 1); jfirst = 1; }
static void jarr_end(void) { jraw("]", 1); jfirst = 0; }
static void jobj(void) { jsep(); jraw("{", 1); jfirst = 1; }
static void jobj_end(void) { jraw("}", 1); jfirst = 0; }
static void jarr_int(long v) { char b[24]; int n = snprintf(b, sizeof(b), "%ld", v); jsep(); jraw(b, n); }
static void jarr_str(const char *v) { jsep(); jquote(v); }

static void jbegin(const char *ev)
{
    jlen = 0; jover = 0; jfirst = 1;
    jraw("{", 1);
    jstr("ev", ev);
}

/* what is built so far goes out as it is (--list-json writes its document in pieces) */
static void jflush(void)
{
    const char *b = jbuf;
    int n = jover ? 0 : jlen;
    while (n > 0)
    {
#ifdef _WIN32
        /* one WriteFile: the frames' processes write to the same pipe, and a write isn't split */
        DWORD w = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, (DWORD) n, &w, 0) || !w) break;
#else
        ssize_t w = write(1, b, (size_t) n);
        if (w < 0) { if (errno == EINTR) continue; break; }
#endif
        b += w; n -= (int) w;
    }
    jlen = 0; jover = 0;
}

static void jend(void)
{
    if (jover)
    {
        jlen = 0; jover = 0; jfirst = 1;
        jraw("{", 1);
        jstr("ev", "warning");
        jstr("msg", "an event too long to send was left out");
    }
    jraw("}\n", 2);
    jflush();
}

/* an event about the frame (or the roll) this process works on */
static void jbegin_at(const char *ev)
{
    jbegin(ev);
    if (cur_roll) jint("roll", cur_roll);
    if (cur_frame) jint("frame", cur_frame);
}

/* a message for the terminal (stderr, with a newline), or a "warning" / fatal "error" event */
static void say(int fatal, const char *fmt, ...)
{
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (child_quiet && !fatal) return;      /* a frame's process: mfdark itself has said it */
    if (worker != 1) { fprintf(stderr, "%s\n", msg); return; }      /* --list-json: stdout is the document alone */
    jbegin_at(fatal ? "error" : "warning");
    if (fatal) jbool("fatal", 1);
    jstr("msg", msg);
    jend();
}

/* ---------------------------------------------------------------- the port: a computer */

static char card_root[1024];            /* ends in '/' */
static int verbose;
static FILE *log_file;
static char model[32] = "Canon";

int fos_port_ms()
{
#ifdef _WIN32
    return (int) GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int) (t.tv_sec * 1000 + t.tv_nsec / 1000000);
#endif
}
void *fos_port_alloc(int size) { return size > 0 ? malloc((size_t) size) : 0; }
void fos_port_free(void *p) { free(p); }
int fos_port_dev_cap() { return 0; }
const char *fos_port_model() { return model; }
const char *fos_port_card() { return card_root; }
void fos_port_log(const char *msg)
{
    if (log_file) { fprintf(log_file, "%s\n", msg); fflush(log_file); }
    if (verbose && worker == 1) { jbegin_at("log"); jstr("msg", msg); jend(); }
    else if (verbose) fprintf(stderr, "  %s\n", msg);
}

/* never anything written on the card: path, or the nearest folder above it that is there */
static int on_card(const char *path)
{
    char root[4096], real[4096], p[4096];
    if (!realpath(card_root, root)) return 0;
    snprintf(p, sizeof(p), "%s", path);
    while (!realpath(p, real))
    {
        char *s = strrchr(p, '/');
        if (!s) { if (!getcwd(real, sizeof(real))) return 1; break; }
        if (s == p) { s[1] = 0; if (!realpath(p, real)) return 1; break; }
#ifdef _WIN32
        if (s == p + 2 && p[1] == ':') { s[1] = 0; if (!realpath(p, real)) return 1; break; }     /* C:/ */
#endif
        *s = 0;
    }
#ifdef _WIN32
    slashes(real);
#endif
    size_t n = strlen(root);
    return !path_ncmp(real, root, n) && (real[n] == '/' || real[n] == 0);
}

void *fos_port_open(const char *path, int write)
{
    if (write)
    {
        /* the file needn't exist yet: its folder is what is checked */
        char dir[1024];
        snprintf(dir, sizeof(dir), "%s", path);
        char *s = strrchr(dir, '/');
        if (s) *s = 0;
        if (on_card(s ? dir : ".")) { say(0, "mfdark: refusing to write on the card: %s", path); return 0; }
    }
    return fopen(path, write ? "wb" : "rb");
}
int fos_port_read(void *f, void *buf, int size) { return (int) fread(buf, 1, (size_t) size, f); }
int fos_port_write(void *f, const void *buf, int size) { return (int) fwrite(buf, 1, (size_t) size, f); }
int fos_port_seek(void *f, int offset) { return fseek(f, offset, SEEK_SET); }
void fos_port_close(void *f) { if (f) fclose(f); }
/* a frame stopped part way takes its JPEG off again: never anything on the card */
int fos_port_remove(const char *path) { return on_card(path) ? -1 : remove(path) ? -1 : 0; }
int fos_port_size(const char *path)
{
    struct stat st;
    return path && *path && !stat(path, &st) ? (int) st.st_size : -1;
}

/* ---------------------------------------------------------------- the rolls on the card */

#define MAX_ROLLS 256
#define MAX_FRAMES FOS_MAX_FRAMES

struct frame { int no; char path[1024]; char name[64]; char when[20]; char fstop[8]; int found; };
struct roll
{
    int number;
    char film[32];
    int exposures;
    char loaded[20];
    int nlogs;
    char logs[8][1024];
    struct frame frames[MAX_FRAMES + 1];        /* by frame number */
    int shot;
    int rewound;                                /* a log says "# rewound" */
};
static struct roll rolls[MAX_ROLLS];
static int nrolls;

static struct roll *roll_of(int number)
{
    for (int i = 0; i < nrolls; i++)
        if (rolls[i].number == number) return &rolls[i];
    if (nrolls == MAX_ROLLS) return 0;
    struct roll *r = &rolls[nrolls++];
    memset(r, 0, sizeof(*r));
    r->number = number;
    r->exposures = 36;
    return r;
}

static int file_exists(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode);
}

/* the frame's file, by Canon's name for it if that isn't the log's (as fos_lab: '_' first in
 * Adobe RGB, IMG_ or _MG_ where the log has the user prefix) */
static int find_frame(const char *dir, const char *name, char *out, int size)
{
    snprintf(out, size, "%s/%s", dir, name);
    if (file_exists(out)) return 1;
    if (strlen(name) != 12 || name[8] != '.') return 0;
    const char *pre[3] = { 0, "IMG_", "_MG_" };
    for (int k = 0; k < 3; k++)
    {
        char n[13];
        memcpy(n, name, 13);
        if (k) memcpy(n, pre[k], 4);
        else n[0] = '_';
        snprintf(out, size, "%s/%s", dir, n);
        if (file_exists(out)) return 1;
    }
    snprintf(out, size, "%s/%s", dir, name);
    return 0;
}

static void read_log(struct roll *r, const char *dir, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    if (r->nlogs < 8) snprintf(r->logs[r->nlogs++], sizeof(r->logs[0]), "%s", path);
    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' && !strncmp(p, "# rewound", 9)) r->rewound = 1;
        if (!*p || *p == '#') continue;
        if (*p >= '0' && *p <= '9')
        {
            /* "12  IMG_0012.CR2  2026-08-08 09:15:15  f/2.8" */
            int no;
            char name[64] = "", day[16] = "", tm[16] = "", fs[16] = "";
            int n = sscanf(p, "%d %63s %15s %15s %15s", &no, name, day, tm, fs);
            if (n < 2 || no < 1 || no > MAX_FRAMES) continue;
            struct frame *fr = &r->frames[no];
            fr->no = no;
            snprintf(fr->name, sizeof(fr->name), "%s", name);
            fr->found = find_frame(dir, name, fr->path, sizeof(fr->path));
            if (n >= 4) snprintf(fr->when, sizeof(fr->when), "%s %.5s", day, tm);
            else fr->when[0] = 0;
            snprintf(fr->fstop, sizeof(fr->fstop), "%s", n >= 5 && !strncmp(fs, "f/", 2) ? fs + 2 : "");
            if (no > r->shot) r->shot = no;
        }
        else
        {
            char *eq = strchr(p, '=');
            if (!eq) continue;
            char *k = p, *v = eq + 1, *e = eq;
            while (e > k && e[-1] == ' ') e--;
            *e = 0;
            while (*v == ' ') v++;
            if (!strcmp(k, "film")) snprintf(r->film, sizeof(r->film), "%s", v);
            else if (!strcmp(k, "exposures")) r->exposures = atoi(v);
            else if (!strcmp(k, "loaded") && (!r->loaded[0] || strncmp(v, r->loaded, 16) < 0))
                snprintf(r->loaded, sizeof(r->loaded), "%.16s", v);
        }
    }
    fclose(f);
}

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

static int scan_card(void)
{
    char dcim[1100];
    snprintf(dcim, sizeof(dcim), "%sDCIM", card_root);
    struct dirent **folders;
    int nf = scandir(dcim, &folders, 0, by_name);
    if (nf < 0) { say(1, "mfdark: no DCIM folder in %s", card_root); return -1; }
    for (int i = 0; i < nf; i++)
    {
        const char *fn = folders[i]->d_name;
        /* Canon's folders: three digits and five characters, "100EOS_R" */
        if (strlen(fn) == 8 && fn[0] >= '1' && fn[0] <= '9')
        {
            char dir[1200];
            snprintf(dir, sizeof(dir), "%s/%s", dcim, fn);
            struct dirent **files;
            int n = scandir(dir, &files, 0, by_name);
            for (int k = 0; k < n; k++)
            {
                const char *name = files[k]->d_name;
                if (!strncasecmp(name, "ROLL_", 5) && strlen(name) == 12 && !strcasecmp(name + 8, ".TXT"))
                {
                    struct roll *r = roll_of(atoi(name + 5));
                    char path[1300];
                    snprintf(path, sizeof(path), "%s/%s", dir, name);
                    if (r) read_log(r, dir, path);
                }
                free(files[k]);
            }
            if (n >= 0) free(files);
        }
        free(folders[i]);
    }
    free(folders);
    /* oldest first */
    for (int i = 1; i < nrolls; i++)
        for (int j = i; j > 0 && (strcmp(rolls[j - 1].loaded, rolls[j].loaded) > 0 ||
                                  (!strcmp(rolls[j - 1].loaded, rolls[j].loaded) && rolls[j - 1].number > rolls[j].number)); j--)
        {
            struct roll t = rolls[j - 1]; rolls[j - 1] = rolls[j]; rolls[j] = t;
        }
    return nrolls;
}

static int film_index(const char *key)
{
    for (int i = 0; i < fos_nfilms; i++)
        if (!strcmp(fos_films[i].key, key)) return i;
    return -1;
}

static int frame_is_raw(const struct frame *f)
{
    const char *dot = strrchr(f->name, '.');
    return dot && (!strcasecmp(dot, ".CR3") || !strcasecmp(dot, ".CR2"));
}

/* ---------------------------------------------------------------- developing */

static const char *size_names[] = { "small", "medium", "large", "full" };

/* the body's name from the file, for the JPEG's EXIF ("Canon EOS R") */
static void read_model(const char *path)
{
    snprintf(model, sizeof(model), "Canon");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static char buf[1 << 16];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    for (size_t i = 0; i + 9 < n; i++)
        if (!memcmp(buf + i, "Canon EOS", 9))
        {
            snprintf(model, sizeof(model), "%.31s", buf + i);
            return;
        }
}

struct job { const struct roll *r; const struct frame *f; int film; char jpeg[1300]; char work[1300]; };

/* --worker: the latent image coming up on the paper, a PGM beside the frame's work file, every
 * LATENT_MS while the RAW is read (and once more when it is all read); progress after every step */
#define LATENT_W 360
#define LATENT_H 240
#define LATENT_MS 250
#define STEP_MS 100

static const char *const doing_names[] = { "mixing", "developing", "fixing", "drying", "done", "failed", "enlarging" };

static int write_latent(const char *path, const uint8_t *lum)
{
    char tmp[1450];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    fprintf(f, "P5\n%d %d\n255\n", LATENT_W, LATENT_H);
    int ok = fwrite(lum, 1, LATENT_W * LATENT_H, f) == LATENT_W * LATENT_H;
    ok &= !fclose(f);
    /* renamed into place: a reader never sees half a picture */
#ifdef _WIN32
    if (ok && !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) ok = 0;     /* rename() won't replace */
    if (!ok) { remove(tmp); return 0; }
#else
    if (!ok || rename(tmp, path)) { remove(tmp); return 0; }
#endif
    return 1;
}

static int worker_steps(const struct job *j, struct fos_dev *d)
{
    static uint8_t lum[LATENT_W * LATENT_H];
    char lp[1400];
    const char *s = strrchr(j->work, '/');
    snprintf(lp, sizeof(lp), "%.*s/%02d.latent.pgm", s ? (int) (s - j->work) : 1, s ? j->work : ".", j->f->no);
    int t0 = fos_port_ms(), t_latent = t0 - LATENT_MS, pending = 0, was_live = 0, last_p = -1, last_doing = -1, p;
    do
    {
        p = fos_dev_step(d, STEP_MS);
        int now = fos_port_ms();
        int live = p >= 0 && fos_dev_preview(d, lum, LATENT_W, LATENT_H);
        if (live) pending = 1;
        /* the last one, the whole picture, as the RAW is through (lum keeps it: preview leaves it alone then) */
        int last = was_live && !live;
        was_live = live;
        if ((pending && now - t_latent >= LATENT_MS) || last)
        {
            pending = 0;
            t_latent = now;
            if (write_latent(lp, lum))
            {
                jbegin_at("latent");
                jstr("path", lp);
                jint("w", LATENT_W);
                jint("h", LATENT_H);
                jbool("final", last);
                jend();
            }
        }
        int doing = p < 0 ? FOS_DEV_FAILED : fos_dev_doing(d);
        if (p >= 0 && (p != last_p || doing != last_doing))
        {
            jbegin_at("progress");
            jint("p", p);
            jstr("stage", doing >= 0 && doing <= FOS_DEV_ENLARGING ? doing_names[doing] : "?");
            jint("stage_no", doing);
            jint("ms", now - t0);
            jend();
            last_p = p;
            last_doing = doing;
        }
    } while (p >= 0 && p < 1000);
    return p;
}

/* one frame, in its own process: 0 when the JPEG is written */
static int develop(const struct job *j, int size, int stamp, const char *thumb_path)
{
    read_model(j->f->path);
    struct fos_dev *d = fos_dev_start(j->f->path, j->work, j->film, j->f->no, j->f->when, j->f->fstop);
    if (!d)
    {
        if (worker) { jbegin_at("frame_error"); jstr("error", "can't start"); jend(); }
        else fprintf(stderr, "frame %d: can't start\n", j->f->no);
        return 1;
    }
    fos_dev_jpeg(d, j->jpeg);
    if (size > FOS_SIZE_S) fos_dev_big(d, size, 0);
    if (stamp) fos_dev_stamp(d, 1);
    int p;
    if (worker) p = worker_steps(j, d);
    else while ((p = fos_dev_step(d, 1000)) >= 0 && p < 1000) {}
    if (p < 0)
    {
        if (worker) { jbegin_at("frame_error"); jstr("error", fos_dev_error(d)); jend(); }
        else fprintf(stderr, "  frame %d (%s): %s\n", j->f->no, j->f->name, fos_dev_error(d));
        fos_dev_free(d);
        return 1;
    }
    int w = 0, h = 0, made = fos_dev_made(d, &w, &h);
    FILE *t = fopen(thumb_path, "wb");
    if (t) { fwrite(fos_dev_thumb(d), 1, FOS_THUMB_W * FOS_THUMB_H * 3, t); fclose(t); }
    fos_dev_free(d);
    remove(j->work);
    if (worker)
    {
        jbegin_at("frame_made");
        jstr("jpeg", j->jpeg);
        jint("w", w);
        jint("h", h);
        jstr("size", made >= 0 && made <= 3 ? size_names[made] : "?");
        jstr("wanted", size_names[size]);
        jend();
    }
    if (made != size)
    {
        if (worker) say(0, "made %s, not %s (no memory for it)", size_names[made], size_names[size]);
        else fprintf(stderr, "  frame %d: made %s, not %s (no memory for it)\n", j->f->no, size_names[made], size_names[size]);
    }
    return 0;
}

static int mkdir1(const char *p)
{
    struct stat st;
    if (!mkdir(p, 0777) || errno == EEXIST) return 0;
    return !stat(p, &st) && S_ISDIR(st.st_mode) ? 0 : -1;      /* "C:" on Windows, say */
}

static int mkdirs(const char *path)
{
    char p[1300];
    snprintf(p, sizeof(p), "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') { *s = 0; if (mkdir1(p)) return -1; *s = '/'; }
    return mkdir1(p);
}

static void copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb");
    if (!a) return;
    FILE *b = fopen(to, "wb");
    if (b)
    {
        char buf[8192];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), a)) > 0) fwrite(buf, 1, n, b);
        fclose(b);
    }
    fclose(a);
}

/* the roll's folder: "R007 Nov28 Portra400", as the camera names its DCIM ones with the roll's number first */
static void roll_dir(char *buf, int size, const char *out, const struct roll *r, int film, const char *first_when)
{
    static const char months[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const char *w = first_when && strlen(first_when) >= 10 ? first_when : r->loaded;
    int m = strlen(w) >= 10 ? atoi(w + 5) : 0, d = m ? atoi(w + 8) : 0;
    const char *fname = fos_films[film].shortname ? fos_films[film].shortname : fos_films[film].key;
    if (m >= 1 && m <= 12) snprintf(buf, size, "%s/R%03d %s%02d %s", out, r->number, months[m - 1], d, fname);
    else snprintf(buf, size, "%s/R%03d %s", out, r->number, fname);
}

/* the roll's folder for its prints, by the film it is developed as */
static void roll_dir_of(char *buf, int size, const char *out, const struct roll *r, int film)
{
    const char *first = 0;
    for (int k = 1; k <= MAX_FRAMES && !first; k++) if (r->frames[k].no && r->frames[k].when[0]) first = r->frames[k].when;
    roll_dir(buf, size, out, r, film, first);
}

/* 1 when SHEET.JPG is written */
static int contact_sheet(const char *dir, const struct roll *r, int film, const int *nos, int n)
{
    const int cols = 6, gap = 8, rows = (n + cols - 1) / cols;
    const int W = cols * FOS_THUMB_W + (cols + 1) * gap, H = rows * FOS_THUMB_H + (rows + 1) * gap;
    if (n <= 0) return 0;
    uint8_t *px = malloc((size_t) W * H * 3);
    if (!px) return 0;
    memset(px, 0x1c, (size_t) W * H * 3);
    for (int i = 0; i < n; i++)
    {
        char tp[1400];
        snprintf(tp, sizeof(tp), "%s/.work/%02d.thumb", dir, nos[i]);
        FILE *t = fopen(tp, "rb");
        if (!t) continue;
        static uint8_t th[FOS_THUMB_W * FOS_THUMB_H * 3];
        size_t got = fread(th, 1, sizeof(th), t);
        fclose(t);
        if (got != sizeof(th)) continue;
        int x0 = gap + (i % cols) * (FOS_THUMB_W + gap), y0 = gap + (i / cols) * (FOS_THUMB_H + gap);
        for (int y = 0; y < FOS_THUMB_H; y++)
            memcpy(px + ((size_t) (y0 + y) * W + x0) * 3, th + (size_t) y * FOS_THUMB_W * 3, FOS_THUMB_W * 3);
    }
    char path[1400], desc[64];
    snprintf(path, sizeof(path), "%s/SHEET.JPG", dir);
    snprintf(desc, sizeof(desc), "%s %s, roll %03d", fos_films[film].brand, fos_films[film].name, r->number);
    struct fos_jpeg_meta m = { r->loaded, desc, 0 };
    int ok = fos_jpeg_write(path, px, W * 3, W, H, 92, &m) != 0;
    if (!ok) say(0, "  can't write %s", path);
    free(px);
    return ok;
}

static int load_films(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *blob = malloc((size_t) n);         /* kept: the films point into it */
    int ok = blob && fread(blob, 1, (size_t) n, f) == (size_t) n && fos_films_load(blob, (int) n);
    fclose(f);
    if (!ok) { say(0, "mfdark: %s isn't a film file", path); free(blob); }
    return ok;
}

static int default_jobs(int size)
{
    /* a Full frame takes about 300 MB, Large 80 */
    long long per = size == 3 ? 320LL << 20 : size == 2 ? 96LL << 20 : 48LL << 20, cores, mem = 0;
#ifdef _WIN32
    MEMORYSTATUSEX ms = { .dwLength = sizeof(ms) };
    cores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (GlobalMemoryStatusEx(&ms)) mem = (long long) ms.ullAvailPhys;
    if (cores > 32) cores = 32;                 /* the frames' processes are waited on 64 at most */
#else
    struct sysinfo si;
    cores = sysconf(_SC_NPROCESSORS_ONLN);
    FILE *f = fopen("/proc/meminfo", "r");
    if (f)
    {
        char line[128];
        long kb;
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, "MemAvailable: %ld kB", &kb) == 1) { mem = kb * 1024LL; break; }
        fclose(f);
    }
    if (!mem && !sysinfo(&si)) mem = (long long) si.freeram * si.mem_unit;
#endif
    long long j = mem / per - 1;
    if (j > cores) j = cores;
    return j < 1 ? 1 : (int) j;
}

/* what becomes of frame k of a roll developed into dir; j gets its paths, tp its thumbnail's */
enum { PLAN_NONE, PLAN_JPEG, PLAN_NORAW, PLAN_LONG, PLAN_BEFORE, PLAN_DEVELOP };
static int frame_plan(const struct roll *r, int k, const char *dir, const char *work, int film, int force,
                      struct job *j, char *tp, int tp_size)
{
    const struct frame *f = &r->frames[k];
    if (!f->no) return PLAN_NONE;
    if (!frame_is_raw(f)) return PLAN_JPEG;
    if (!f->found) return PLAN_NORAW;
    j->r = r; j->f = f; j->film = film;
    char base[64];
    snprintf(base, sizeof(base), "%s", strrchr(f->path, '/') + 1);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    snprintf(j->jpeg, sizeof(j->jpeg), "%s/%s.JPG", dir, base);
    snprintf(j->work, sizeof(j->work), "%s/%02d.FOP", work, k);
    snprintf(tp, tp_size, "%s/%02d.thumb", work, k);
    if (strlen(f->path) >= 128 || strlen(j->work) >= 128 || strlen(j->jpeg) >= 160) return PLAN_LONG;
    if (!force && file_exists(j->jpeg) && file_exists(tp)) return PLAN_BEFORE;
    return PLAN_DEVELOP;
}

static int want_frames[MAX_FRAMES + 1], nwant_frames;
static int frame_picked(int k)
{
    if (!nwant_frames) return 1;
    for (int i = 0; i < nwant_frames; i++) if (want_frames[i] == k) return 1;
    return 0;
}

/* --worker -l / --list-json: a film, and a roll with its frames and what of it is developed on this
 * computer. Field names keep clear of the camera darkroom's (developed, sheet: its own prints in
 * ML/DARKROOM), which the GUI reads under those names */
static void film_fields(int i)
{
    const struct fos_film *f = &fos_films[i];
    jint("index", i);
    jstr("key", f->key);
    jstr("brand", f->brand);
    jstr("name", f->name);
    jstr("process", f->process);
    jstr("shortname", f->shortname);
    jint("iso", f->box_iso);
    /* its colour table (LOOKnn.LUT in -t): developing without one fails "no colour table" */
    int t = fos_dev_table_state(i);
    jstr("table", t == 1 ? "ok" : t == -1 ? "stale" : t == -2 ? "bad" : "missing");
}

/* where the tables and films came from (the end of -l, and --list-json's document) */
static char tables_dir[1300], films_from[1300];
static int films_loaded;
static void source_fields(void)
{
    jstr("tables", tables_dir);
    jstr("films_file", films_from[0] ? films_from : 0);
    jbool("films_file_ok", films_loaded);
}

static void roll_fields(const struct roll *r, const char *out, const char *film_key)
{
    int raws = 0, logged = 0, jpeg_only = 0, missing = 0, prints = 0;
    const char *last = "";
    for (int k = 1; k <= MAX_FRAMES; k++)
    {
        const struct frame *f = &r->frames[k];
        if (!f->no) continue;
        logged++;
        if (!frame_is_raw(f)) jpeg_only++;
        else if (f->found) raws++;
        else missing++;
        if (f->when[0]) last = f->when;
    }
    const char *folder = r->nlogs ? strstr(r->logs[0], "DCIM/") : 0;
    char fold[16];
    snprintf(fold, sizeof(fold), "%.13s", folder ? folder : "");
    int own = film_index(r->film), film = film_index(film_key ? film_key : r->film);
    char dir[1300] = "", work[1400] = "";
    if (film >= 0) { roll_dir_of(dir, sizeof(dir), out, r, film); snprintf(work, sizeof(work), "%s/.work", dir); }
    jint("number", r->number);
    jstr("film", r->film);
    jbool("gone", own < 0);
    if (own >= 0) { jstr("film_brand", fos_films[own].brand); jstr("film_name", fos_films[own].name); }
    jint("exposures", r->exposures);
    jint("shot", r->shot);
    jint("logged", logged);
    jint("raws", raws);
    jint("jpeg_only", jpeg_only);
    jint("missing", missing);
    jstr("loaded", r->loaded);
    jstr("last", last);
    jbool("rewound", r->rewound);
    jstr("folder", folder ? fold : 0);
    jarr("logs");
    for (int k = 0; k < r->nlogs; k++) jarr_str(r->logs[k]);
    jarr_end();
    jstr("develop_as", film >= 0 ? fos_films[film].key : 0);
    jstr("prints_dir", film >= 0 ? dir : 0);
    char sheet[1400];
    snprintf(sheet, sizeof(sheet), "%s/SHEET.JPG", dir);
    jstr("prints_sheet", film >= 0 && file_exists(sheet) ? sheet : 0);
    jarr("frames");
    for (int k = 1; k <= MAX_FRAMES; k++)
    {
        const struct frame *f = &r->frames[k];
        if (!f->no) continue;
        static struct job j;
        char tp[1400];
        int plan = film >= 0 ? frame_plan(r, k, dir, work, film, 0, &j, tp, sizeof(tp)) : PLAN_NONE;
        jobj();
        jint("no", k);
        jstr("name", f->name);
        jstr("path", f->found ? f->path : 0);
        jbool("raw", frame_is_raw(f));
        jstr("when", f->when);
        jstr("fstop", f->fstop);
        jstr("jpeg", plan >= PLAN_LONG ? j.jpeg : 0);
        jbool("printed", plan == PLAN_BEFORE);
        if (plan == PLAN_BEFORE) { jstr("thumb", tp); prints++; }
        jobj_end();
    }
    jarr_end();
    jint("prints", prints);
}

/* the films, then the rolls (oldest first): as events (--worker -l), or as one JSON document
 * (--list-json), written a film / a roll at a time */
static void list_json(const char *out, const char *film_key, int doc)
{
    if (!doc)
    {
        for (int i = 0; i < fos_nfilms; i++) { jbegin("film"); film_fields(i); jend(); }
        for (int i = 0; i < nrolls; i++) { jbegin("roll"); roll_fields(&rolls[i], out, film_key); jend(); }
        jbegin("end");
        jint("rolls", nrolls);
        source_fields();
        jend();
        return;
    }
    jlen = 0; jover = 0; jfirst = 1;
    jraw("{", 1);
    jstr("mfdark", MFILM_VERSION);
    jint("proto", WORKER_PROTO);
    jstr("card", card_root);
    source_fields();
    jarr("films");
    jflush();
    for (int i = 0; i < fos_nfilms; i++) { jobj(); film_fields(i); jobj_end(); jflush(); }
    jarr_end();
    jarr("rolls");
    jflush();
    for (int i = 0; i < nrolls; i++) { jobj(); roll_fields(&rolls[i], out, film_key); jobj_end(); jflush(); }
    jarr_end();
    jraw("}\n", 2);
    jflush();
}

/* ---------------------------------------------------------------- the frames being developed */

static struct job js[MAX_FRAMES + 1];
static pid_t pids[MAX_FRAMES + 1];      /* by frame; the signal handler reads them */
static int t_start[MAX_FRAMES + 1], nos[MAX_FRAMES], nn, running, done, failed, skipped;
static volatile sig_atomic_t cancel_sig;

#ifdef _WIN32
static HANDLE procs[MAX_FRAMES + 1];    /* by frame, beside pids */
static HANDLE frames_job;               /* the frames' processes: they go if mfdark is killed */
static HANDLE resume_thread;            /* the frame's process just made, still held */
#define kill(pid, sig) win_kill(pid)
static void win_kill(pid_t pid)
{
    for (int q = 1; q <= MAX_FRAMES; q++)
        if (pids[q] == pid && procs[q]) TerminateProcess(procs[q], 128 + SIGTERM);
}

/* a frame's process: mfdark.exe again with the same command line, MFDARK_FRAME=roll:frame saying
 * which frame (main's frame_child); stdout and stderr are this process's, so its events go out on
 * the same pipe. Its pid, or -1 */
static pid_t spawn_frame(int roll, int k)
{
    wchar_t exe[4096], val[32];
    if (!GetModuleFileNameW(0, exe, 4096)) return -1;
    if (!frames_job && (frames_job = CreateJobObjectW(0, 0)))
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof(li));
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(frames_job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    HANDLE std[3] = { si.hStdInput, si.hStdOutput, si.hStdError };
    for (int i = 0; i < 3; i++)
        if (std[i] && std[i] != INVALID_HANDLE_VALUE) SetHandleInformation(std[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    swprintf(val, 32, L"%d:%d", roll, k);
    SetEnvironmentVariableW(L"MFDARK_FRAME", val);
    wchar_t *cl = _wcsdup(GetCommandLineW());
    BOOL ok = cl && CreateProcessW(exe, cl, 0, 0, TRUE, CREATE_SUSPENDED, 0, 0, &si, &pi);
    DWORD err = GetLastError();
    SetEnvironmentVariableW(L"MFDARK_FRAME", 0);
    free(cl);
    if (!ok) { errno = err == ERROR_NOT_ENOUGH_MEMORY ? ENOMEM : EAGAIN; return -1; }
    if (frames_job) AssignProcessToJobObject(frames_job, pi.hProcess);
    resume_thread = pi.hThread;                 /* started by win_resume, after its frame_start */
    procs[k] = pi.hProcess;
    return (pid_t) pi.dwProcessId;
}
static void win_resume(void)
{
    if (!resume_thread) return;
    ResumeThread(resume_thread);
    CloseHandle(resume_thread);
    resume_thread = 0;
}

/* frame q's process is through: its exit code in st */
static void win_close(int q, int *st)
{
    DWORD code = 1;
    GetExitCodeProcess(procs[q], &code);
    *st = (int) code;
    CloseHandle(procs[q]);
    procs[q] = 0;
}

/* wait(): a frame's process that is through, its pid; -1 and EINTR after 100 ms (cancel_sig is
 * looked at then), -1 and ECHILD when none runs */
static pid_t win_wait(int *st)
{
    HANDLE hs[MAXIMUM_WAIT_OBJECTS];
    int qs[MAXIMUM_WAIT_OBJECTS], n = 0;
    for (int q = 1; q <= MAX_FRAMES && n < MAXIMUM_WAIT_OBJECTS; q++)
        if (pids[q] > 0 && procs[q]) { hs[n] = procs[q]; qs[n++] = q; }
    if (!n) { errno = ECHILD; return -1; }
    DWORD w = WaitForMultipleObjects((DWORD) n, hs, FALSE, 100);
    if (w >= WAIT_OBJECT_0 && w < WAIT_OBJECT_0 + (DWORD) n)
    {
        int q = qs[w - WAIT_OBJECT_0];
        win_close(q, st);
        return pids[q];
    }
    errno = EINTR;
    return -1;
}
#define wait(st) win_wait(st)

/* waitpid(pids[q], st, 0) */
static pid_t win_waitpid(int q, int *st)
{
    if (!procs[q]) return -1;
    WaitForSingleObject(procs[q], INFINITE);
    win_close(q, st);
    return pids[q];
}

/* --worker: a line "cancel" on stdin, or Ctrl+C / Ctrl+Break, is SIGTERM / SIGINT (main's loop
 * sees cancel_sig within 100 ms and calls cancel_all) */
static DWORD WINAPI stdin_watch(void *arg)
{
    (void) arg;
    char buf[256], line[64];
    int len = 0;
    DWORD n;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, sizeof(buf), &n, 0) && n > 0)
        for (DWORD i = 0; i < n; i++)
        {
            if (buf[i] == '\n' || buf[i] == '\r')
            {
                line[len] = 0;
                if (!strcmp(line, "cancel")) { cancel_sig = SIGTERM; return 0; }
                len = 0;
            }
            else if (len < (int) sizeof(line) - 1) line[len++] = buf[i];
        }
    return 0;                                   /* stdin closed: nothing more can come */
}
static BOOL WINAPI on_console_ctrl(DWORD type)
{
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT && type != CTRL_CLOSE_EVENT) return FALSE;
    cancel_sig = SIGINT;
    return TRUE;
}

/* darkroom.log: appended to by every frame's process, each line whole (FILE_APPEND_DATA) */
static FILE *open_log(const char *path)
{
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int fd = _open_osfhandle((intptr_t) h, _O_WRONLY | _O_BINARY);
    if (fd < 0) { CloseHandle(h); return 0; }
    FILE *f = _fdopen(fd, "ab");
    if (!f) _close(fd);
    return f;
}
#else
static FILE *open_log(const char *path) { return fopen(path, "a"); }
#endif

static void on_cancel(int sig)
{
    cancel_sig = sig;
    for (int q = 1; q <= MAX_FRAMES; q++) if (pids[q] > 0) kill(pids[q], SIGTERM);
}

static void frame_end_event(int q, int ok, int st, int cancelled)
{
    jbegin("frame_end");
    jint("roll", js[q].r->number);
    jint("frame", q);
    jstr("name", js[q].f->name);
    jbool("ok", ok);
    jsecs("secs", fos_port_ms() - t_start[q]);
    if (ok)
    {
        char tp[1400];
        const char *s = strrchr(js[q].work, '/');
        snprintf(tp, sizeof(tp), "%.*s/%02d.thumb", s ? (int) (s - js[q].work) : 1, s ? js[q].work : ".", q);
        jstr("jpeg", js[q].jpeg);
        jstr("thumb", tp);
    }
    else if (cancelled) jbool("cancelled", 1);
    else if (WIFSIGNALED(st))
    {
        char e[64];
        snprintf(e, sizeof(e), "killed by signal %d", WTERMSIG(st));
        jstr("error", e);
    }
    else jint("exit", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    jend();
}

/* a frame's process is through */
static void reap(pid_t p, int st)
{
    for (int q = 1; q <= MAX_FRAMES; q++)
        if (pids[q] == p)
        {
            pids[q] = 0; running--;
            int ok = WIFEXITED(st) && !WEXITSTATUS(st);
            if (ok) { done++; nos[nn++] = q; }
            else failed++;
            if (worker) frame_end_event(q, ok, st, 0);
            else if (ok) printf("  frame %2d %s: %.1f s\n", q, js[q].f->name, (fos_port_ms() - t_start[q]) / 1000.0);
            else printf("  frame %2d %s: failed\n", q, js[q].f->name);
            fflush(stdout);
        }
}

/* --worker, SIGTERM or SIGINT: the frames being developed are stopped and their files taken off */
static void cancel_all(void)
{
    for (int q = 1; q <= MAX_FRAMES; q++) if (pids[q] > 0) kill(pids[q], SIGTERM);
    for (int q = 1; q <= MAX_FRAMES; q++)
        if (pids[q] > 0)
        {
            int st;
            pid_t p;
#ifdef _WIN32
            p = win_waitpid(q, &st);
#else
            while ((p = waitpid(pids[q], &st, 0)) < 0 && errno == EINTR) {}
#endif
            if (p > 0 && WIFEXITED(st) && !WEXITSTATUS(st)) { reap(p, st); continue; }       /* it was through */
            remove(js[q].jpeg);
            remove(js[q].work);
            char lp[1400];
            const char *s = strrchr(js[q].work, '/');
            snprintf(lp, sizeof(lp), "%.*s/%02d.latent.pgm", s ? (int) (s - js[q].work) : 1, s ? js[q].work : ".", q);
            remove(lp);
            strncat(lp, ".tmp", sizeof(lp) - strlen(lp) - 1);
            remove(lp);
            pids[q] = 0; running--; failed++;
            frame_end_event(q, 0, st, 1);
        }
    if (log_file) { fclose(log_file); log_file = 0; }
    jbegin("cancelled");
    jint("signal", cancel_sig);
    jint("developed", done);
    jint("failed", failed);
    jend();
    exit(128 + cancel_sig);
}

static void usage(void)
{
    fprintf(stderr,
            "mfdark %s: M-Film's darkroom on a computer\n"
            "usage: mfdark [-l] [-r N]... [-n N]... [-s small|medium|large|full] [-f FILM] [-o DIR] [-t TABLES]\n"
            "              [-m FOSFILMS.BIN] [-j JOBS] [-d] [-F] [-v] [--worker | --list-json] CARD\n", MFILM_VERSION);
}

int main(int argc, char **argv)
{
    int list = 0, size = 3, jobs = 0, stamp = 0, force = 0, want[MAX_ROLLS], nwant = 0, opt;
    const char *out = "M-Film prints", *tables = 0, *films_file = 0, *film_key = 0;
    static const struct option longs[] = { { "worker", no_argument, 0, 'W' }, { "list-json", no_argument, 0, 'J' }, { 0, 0, 0, 0 } };
    while ((opt = getopt_long(argc, argv, "lr:n:s:f:o:t:m:j:dFvh", longs, 0)) != -1)
    {
        switch (opt)
        {
            case 'l': list = 1; break;
            case 'r': if (nwant < MAX_ROLLS) want[nwant++] = atoi(optarg); break;
            case 'n': if (nwant_frames < MAX_FRAMES) want_frames[nwant_frames++] = atoi(optarg); break;
            case 's':
                size = -1;
                for (int i = 0; i < 4; i++)
                    if (!strcasecmp(optarg, size_names[i]) || (optarg[0] == size_names[i][0] && !optarg[1])) size = i;
                if (size < 0) { fprintf(stderr, "mfdark: no size %s\n", optarg); return 2; }
                break;
            case 'f': film_key = optarg; break;
            case 'o': out = optarg; break;
            case 't': tables = optarg; break;
            case 'm': films_file = optarg; break;
            case 'j': jobs = atoi(optarg); break;
            case 'd': stamp = 1; break;
            case 'F': force = 1; break;
            case 'v': verbose = 1; break;
            case 'W': if (!worker) worker = 1; break;
            case 'J': worker = 2; list = 1; break;          /* --list-json: the -l of --worker, one JSON document */
            default: usage(); return 2;
        }
    }
    if (optind != argc - 1) { usage(); return 2; }
    const char *card = argv[optind];
#ifdef _WIN32
    /* '/' between folders, as everything here joins paths with it */
    static char card_w[1024], out_w[1024], tables_w[1024], films_w[1024];
    const char **const pv[4] = { &card, &out, &tables, &films_file };
    char *const pb[4] = { card_w, out_w, tables_w, films_w };
    for (int i = 0; i < 4; i++)
        if (*pv[i]) { snprintf(pb[i], 1024, "%s", *pv[i]); slashes(pb[i]); *pv[i] = pb[i]; }
    /* a frame's process (spawn_frame): quiet until its frame is under way */
    const char *fc = getenv("MFDARK_FRAME");
    if (fc && sscanf(fc, "%d:%d", &child_roll, &child_frame) == 2 && child_frame >= 1 && child_frame <= MAX_FRAMES)
        frame_child = child_quiet = 1;
    if (jobs > 32) jobs = 32;                   /* win_wait's 64 handles */
#endif
    snprintf(card_root, sizeof(card_root), "%s%s", card, card[0] && card[strlen(card) - 1] == '/' ? "" : "/");
    if (worker == 1 && !frame_child)
    {
        jbegin("hello");
        jint("proto", WORKER_PROTO);
        jstr("version", MFILM_VERSION);
        jint("pid", getpid());
        jstr("card", card_root);
        jend();
        /* SIGTERM / SIGINT stop the frames under way and take their files off (cancel_all) */
#ifdef _WIN32
        /* Windows: a line "cancel" on stdin, Ctrl+C / Ctrl+Break */
        HANDLE t = CreateThread(0, 0, stdin_watch, 0, 0, 0);
        if (t) CloseHandle(t);
        SetConsoleCtrlHandler(on_console_ctrl, TRUE);
#else
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_cancel;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, 0);
        sigaction(SIGINT, &sa, 0);
#endif
    }

    /* the films: the card's file, so the tables' numbers are the card's */
    static char films_path[1300];
    if (!films_file)
    {
        static const char *const try[] = { "ML/data/FOSFILMS.BIN", "ML/DATA/FOSFILMS.BIN" };
        for (int i = 0; i < 2 && !films_file; i++)
        {
            snprintf(films_path, sizeof(films_path), "%s%s", card_root, try[i]);
            if (file_exists(films_path)) films_file = films_path;
        }
    }
    if (films_file)
    {
        snprintf(films_from, sizeof(films_from), "%s", films_file);
        films_loaded = load_films(films_file);
    }
    else say(0, "mfdark: no FOSFILMS.BIN on the card (-m): the built-in films only");
    snprintf(tables_dir, sizeof(tables_dir), "%s", tables ? tables : "");
    if (!tables) snprintf(tables_dir, sizeof(tables_dir), "%sML/DARKROOM", card_root);
    fos_dev_cache(tables_dir);

    if (scan_card() < 0) return 1;
    if (!nrolls) { say(1, "mfdark: no roll logs (DCIM/*/ROLL_nnn.TXT) on %s", card_root); return 1; }

#ifdef _WIN32
    if (frame_child)
    {
        /* the frame main's loop (in mfdark, the parent) picked: what fork's child does on Linux */
        struct roll *r = 0;
        for (int i = 0; i < nrolls; i++) if (rolls[i].number == child_roll) r = &rolls[i];
        int film = r ? film_index(film_key ? film_key : r->film) : -1;
        if (film < 0) return 1;
        char dir[1300], work[1400], tp[1400], lp[1400];
        roll_dir_of(dir, sizeof(dir), out, r, film);
        snprintf(work, sizeof(work), "%s/.work", dir);
        struct job *j = &js[child_frame];
        if (frame_plan(r, child_frame, dir, work, film, 1, j, tp, sizeof(tp)) != PLAN_DEVELOP) return 1;
        snprintf(lp, sizeof(lp), "%s/darkroom.log", dir);
        log_file = open_log(lp);
        child_quiet = 0;
        if (worker) { cur_roll = r->number; cur_frame = child_frame; }
        int e = develop(j, size, stamp, tp);
        if (log_file) fclose(log_file);
        return e;
    }
#endif
    if (list && worker)
    {
        list_json(out, film_key, worker == 2);
        return 0;
    }
    if (list)
    {
        printf("roll  film               frames  RAWs  loaded            card folder\n");
        for (int i = 0; i < nrolls; i++)
        {
            const struct roll *r = &rolls[i];
            int raws = 0, logged = 0;
            for (int k = 1; k <= MAX_FRAMES; k++)
                if (r->frames[k].no) { logged++; if (r->frames[k].found && frame_is_raw(&r->frames[k])) raws++; }
            const char *folder = r->nlogs ? strstr(r->logs[0], "DCIM/") : 0;
            printf("%03d   %-18s %2d/%-4d %4d  %-16s  %.*s%s\n", r->number, r->film, logged, r->exposures, raws, r->loaded,
                   folder ? 13 : 0, folder ? folder : "", film_index(r->film) < 0 ? "  (film not in this build)" : "");
        }
        return 0;
    }

    if (!jobs) jobs = default_jobs(size);
    if (on_card(out)) { say(1, "mfdark: the prints can't go on the card: pick another folder with -o"); return 1; }
    int t_all = fos_port_ms();
#ifndef _WIN32
    sigset_t block, was;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
#endif
    for (int i = 0; i < nrolls; i++)
    {
        const struct roll *r = &rolls[i];
        int pick = !nwant;
        for (int k = 0; k < nwant; k++) pick |= want[k] == r->number;
        if (!pick) continue;
        if (cancel_sig) cancel_all();
        int film = film_index(film_key ? film_key : r->film);
        if (film < 0)
        {
            if (worker)
            {
                char msg[160];
                snprintf(msg, sizeof(msg), "no film \"%s\" in this build: skipped (-f picks another)", film_key ? film_key : r->film);
                jbegin("roll_skip"); jint("roll", r->number); jstr("film", film_key ? film_key : r->film); jstr("msg", msg); jend();
            }
            else fprintf(stderr, "roll %03d: no film \"%s\" in this build: skipped (-f picks another)\n", r->number, film_key ? film_key : r->film);
            continue;
        }
        char dir[1300];
        roll_dir_of(dir, sizeof(dir), out, r, film);
        char work[1400];
        snprintf(work, sizeof(work), "%s/.work", dir);
        if (on_card(dir)) { say(1, "mfdark: the prints can't go on the card (-o)"); return 1; }
        if (mkdirs(work)) { say(1, "mfdark: can't make %s", work); return 1; }
#ifdef _WIN32
        SetFileAttributesA(work, FILE_ATTRIBUTE_HIDDEN);       /* .work is hidden on Linux by its name */
#endif
        char lp[1400];
        snprintf(lp, sizeof(lp), "%s/darkroom.log", dir);
        log_file = open_log(lp);
        for (int k = 0; k < r->nlogs; k++)
        {
            const char *b = strrchr(r->logs[k], '/');
            snprintf(lp, sizeof(lp), "%s/%s", dir, b ? b + 1 : r->logs[k]);
            copy_file(r->logs[k], lp);
        }
        int done0 = done, failed0 = failed, skipped0 = skipped;
        if (worker)
        {
            jbegin("roll_start");
            jint("roll", r->number);
            jstr("film", fos_films[film].key);
            jstr("film_brand", fos_films[film].brand);
            jstr("film_name", fos_films[film].name);
            jstr("dir", dir);
            jstr("size", size_names[size]);
            jint("jobs", jobs);
            jint("shot", r->shot);
            /* the frames it will develop, in that order */
            jarr("develop");
            for (int k = 1; k <= MAX_FRAMES; k++)
            {
                static struct job j;
                char tp[1400];
                if (frame_picked(k) && frame_plan(r, k, dir, work, film, force, &j, tp, sizeof(tp)) == PLAN_DEVELOP) jarr_int(k);
            }
            jarr_end();
            jend();
        }
        else
        {
            printf("roll %03d, %s %s, %d frames: %s, %s, %d at a time\n", r->number, fos_films[film].brand, fos_films[film].name, r->shot,
                   dir, size_names[size], jobs);
            fflush(stdout);
        }

        nn = 0; running = 0;
        memset(pids, 0, sizeof(pids));
        for (int k = 1; k <= MAX_FRAMES; k++)
        {
            const struct frame *f = &r->frames[k];
            struct job *j = &js[k];
            char tp[1400];
            int plan = frame_plan(r, k, dir, work, film, force, j, tp, sizeof(tp));
            if (plan == PLAN_NONE) continue;
            if (!frame_picked(k))
            {
                /* -n: the frames left alone keep their place on the contact sheet */
                if ((plan == PLAN_BEFORE || plan == PLAN_DEVELOP) && file_exists(j->jpeg) && file_exists(tp)) nos[nn++] = k;
                continue;
            }
            if (plan == PLAN_JPEG || plan == PLAN_NORAW)
            {
                if (worker)
                {
                    jbegin("frame_skip"); jint("roll", r->number); jint("frame", k); jstr("name", f->name);
                    jstr("reason", plan == PLAN_JPEG ? "jpeg_only" : "no_raw");
                    jstr("msg", plan == PLAN_JPEG ? "shot as JPEG, nothing to develop" : "no RAW file on the card");
                    jend();
                }
                else if (plan == PLAN_JPEG) printf("  frame %2d %s: shot as JPEG, nothing to develop\n", k, f->name);
                else printf("  frame %2d %s: no RAW file on the card\n", k, f->name);
                skipped++;
                continue;
            }
            if (plan == PLAN_LONG)
            {
                if (worker)
                {
                    jbegin("frame_end"); jint("roll", r->number); jint("frame", k); jstr("name", f->name); jbool("ok", 0);
                    jstr("error", "the path is too long for the darkroom (127 characters): use a shorter -o or card path"); jend();
                }
                else printf("  frame %2d: the path is too long for the darkroom (127 characters): use a shorter -o or card path\n", k);
                failed++;
                continue;
            }
            if (plan == PLAN_BEFORE)
            {
                if (worker)
                {
                    jbegin("frame_skip"); jint("roll", r->number); jint("frame", k); jstr("name", f->name);
                    jstr("reason", "developed_before"); jstr("msg", "developed before (-F does it again)");
                    jstr("jpeg", j->jpeg); jstr("thumb", tp); jend();
                }
                else printf("  frame %2d %s: developed before (-F does it again)\n", k, f->name);
                nos[nn++] = k;
                continue;
            }
            /* a free slot */
            while (running >= jobs)
            {
                int st;
                pid_t p = wait(&st);
                if (p > 0) reap(p, st);
                if (cancel_sig) cancel_all();
            }
            if (cancel_sig) cancel_all();
            fflush(stdout); fflush(stderr);
            if (log_file) fflush(log_file);
#ifdef _WIN32
            pid_t p = spawn_frame(r->number, k);
            const char *how = "CreateProcess";
#else
            const char *how = "fork";
            /* held off while forking: the handler mustn't run in the frame's process, nor miss its pid */
            if (worker) sigprocmask(SIG_BLOCK, &block, &was);
            pid_t p = fork();
            if (p == 0)
            {
                if (worker)
                {
                    signal(SIGTERM, SIG_DFL);
                    signal(SIGINT, SIG_DFL);
                    sigprocmask(SIG_SETMASK, &was, 0);
                    cur_roll = r->number;
                    cur_frame = k;
                }
                _exit(develop(j, size, stamp, tp));
            }
#endif
            if (p < 0)
            {
                if (worker)
                {
#ifndef _WIN32
                    sigprocmask(SIG_SETMASK, &was, 0);
#endif
                    char e[160];
                    snprintf(e, sizeof(e), "%s: %s", how, strerror(errno));
                    jbegin("frame_end"); jint("roll", r->number); jint("frame", k); jstr("name", f->name); jbool("ok", 0);
                    jstr("error", e); jend();
                }
                else perror(how);
                failed++;
                continue;
            }
            pids[k] = p; t_start[k] = fos_port_ms(); running++;
            if (worker)
            {
#ifndef _WIN32
                sigprocmask(SIG_SETMASK, &was, 0);
#endif
                jbegin("frame_start"); jint("roll", r->number); jint("frame", k); jstr("name", f->name); jint("pid", p);
                jstr("jpeg", j->jpeg); jend();
            }
#ifdef _WIN32
            win_resume();
#endif
        }
        while (running > 0)
        {
            int st;
            pid_t p = wait(&st);
            if (p < 0 && errno == EINTR && cancel_sig) cancel_all();
            if (p < 0) { if (errno == EINTR) continue; break; }
            reap(p, st);
            if (cancel_sig) cancel_all();
        }
        /* the sheet in frame order */
        for (int a = 1; a < nn; a++)
            for (int b = a; b > 0 && nos[b - 1] > nos[b]; b--) { int t = nos[b]; nos[b] = nos[b - 1]; nos[b - 1] = t; }
        int sheet = contact_sheet(dir, r, film, nos, nn);
        if (log_file) { fclose(log_file); log_file = 0; }
        if (worker)
        {
            char sp[1400];
            snprintf(sp, sizeof(sp), "%s/SHEET.JPG", dir);
            jbegin("roll_end");
            jint("roll", r->number);
            jint("developed", done - done0);
            jint("failed", failed - failed0);
            jint("skipped", skipped - skipped0);
            jstr("sheet", sheet ? sp : 0);
            jend();
        }
    }
    if (cancel_sig) cancel_all();
    if (worker)
    {
        jbegin("done");
        jint("developed", done);
        jint("failed", failed);
        jint("skipped", skipped);
        jsecs("secs", fos_port_ms() - t_all);
        jint("exit", failed ? 1 : 0);
        jend();
    }
    else printf("%d developed, %d failed, %d with nothing to develop, in %.1f s\n", done, failed, skipped, (fos_port_ms() - t_all) / 1000.0);
    return failed ? 1 : 0;
}
