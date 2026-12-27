/* quickSoundWave : visualiseur cava en wlr-layer-shell + wl_shm (sans Qt ni GPU) */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define BARS 20
#define WAVE_H 200
#define MAX_OUT 8
#define ALPHA 0.80f
/* En dessous de ce seuil (fraction de la hauteur de la vague), on considère
 * cava comme silencieux et on n'affiche rien (évite la ligne résiduelle). */
#define SILENCE_THRESHOLD 0.01f

struct buf { struct wl_buffer *wl; uint32_t *px; size_t size; int w, h, busy; struct out *o; };
struct out {
    struct wl_output *wl; uint32_t name;
    struct wl_surface *surf; struct zwlr_layer_surface_v1 *ls;
    struct wl_callback *frame;
    struct buf b[2];
    int width, height, scale, dirty;
};

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *shell;
static struct out outs[MAX_OUT];

static float bars[BARS];
static uint32_t c_dim = 0x121317, c_pri = 0x758dd7, c_sec = 0x836bc7;
static int bottom = 1, fps = 40;
static char cfg_path[4096], col_path[4096];

/* ─── Dessin ─────────────────────────────────────────────────────────────── */

/* Hauteur (0..1) de la courbe à l'abscisse u (en intervalles de barres).
 * Equivalent exact des quadraticCurveTo du Canvas d'origine. */
static float wave_at(float u) {
    if (u <= 0.5f)
        return bars[0] + (bars[1] - bars[0]) * u;
    if (u >= BARS - 1.5f) {
        float m = (bars[BARS - 2] + bars[BARS - 1]) / 2;
        return m + (bars[BARS - 1] - m) * (u - (BARS - 1.5f)) * 2;
    }
    int i = (int)(u + 0.5f);
    float t = u - (i - 0.5f), s = 1 - t;
    float a = (bars[i - 1] + bars[i]) / 2, b = (bars[i] + bars[i + 1]) / 2;
    return s * s * a + 2 * s * t * bars[i] + t * t * b;
}

#define SUB 4   /* échantillons horizontaux par pixel (lissage des pentes) */

/* Tramage ordonné 8x8 : casse les bandes verticales du dégradé 8 bits. */
static const uint8_t bayer[8][8] = {
    {  0, 32,  8, 40,  2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44,  4, 36, 14, 46,  6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
    {  3, 35, 11, 43,  1, 33,  9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47,  7, 39, 13, 45,  5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 },
};

struct col { float r, g, b, h[SUB], lo, hi; uint32_t full[8]; };

static void mix(struct col *c, uint32_t a, uint32_t b, float t) {
    float *dst[3] = { &c->b, &c->g, &c->r };
    for (int i = 0; i < 3; i++) {
        int x = (a >> 8 * i) & 255, y = (b >> 8 * i) & 255;
        *dst[i] = x + (y - x) * t;
    }
}

/* couleur ARGB prémultipliée, arrondie selon le seuil de tramage d */
static uint32_t premul(const struct col *c, float a, float d) {
    return (uint32_t)(a * 255 + d) << 24 | (uint32_t)(c->r * a + d) << 16 |
           (uint32_t)(c->g * a + d) << 8 | (uint32_t)(c->b * a + d);
}

static void render(struct buf *b) {
    static struct col *col; static int cap;
    int silent = 1;
    for (int i = 0; i < BARS; i++)
        if (bars[i] > SILENCE_THRESHOLD) { silent = 0; break; }
    if (silent) {
        memset(b->px, 0, (size_t)b->w * b->h * 4);
        return;
    }
    if (b->w > cap) {
        cap = b->w;
        col = realloc(col, cap * sizeof *col);
        if (!col) exit(1);
    }
    for (int x = 0; x < b->w; x++) {
        struct col *c = &col[x];
        float p = (x + 0.5f) / b->w;
        if (p < 0.3f) mix(c, c_dim, c_pri, p / 0.3f);
        else if (p < 0.6f) mix(c, c_pri, c_sec, (p - 0.3f) / 0.3f);
        else mix(c, c_sec, c_pri, (p - 0.6f) / 0.4f);
        for (int y = 0; y < 8; y++)              /* plein : précalculé */
            c->full[y] = premul(c, ALPHA, (bayer[y][x & 7] + 0.5f) / 64);
        for (int k = 0; k < SUB; k++) {
            float u = (x + (k + 0.5f) / SUB) / b->w * (BARS - 1);
            float h = wave_at(u) * b->h;
            c->h[k] = h;
            if (!k || h < c->lo) c->lo = h;
            if (!k || h > c->hi) c->hi = h;
        }
    }
    for (int y = 0; y < b->h; y++) {
        uint32_t *row = b->px + (size_t)y * b->w;
        int d = bottom ? b->h - 1 - y : y;          /* distance au bord */
        for (int x = 0; x < b->w; x++) {
            const struct col *c = &col[x];
            if (c->lo >= d + 1) { row[x] = c->full[y & 7]; continue; }
            float cov = 0;
            if (c->hi > d) {                   /* pixel du contour */
                for (int k = 0; k < SUB; k++) {
                    float v = c->h[k] - d;
                    cov += v >= 1 ? 1 : v > 0 ? v : 0;
                }
                cov /= SUB;
            }
            row[x] = cov > 0 ? premul(c, ALPHA * cov, (bayer[y & 7][x & 7] + 0.5f) / 64) : 0;
        }
    }
}

/* ─── Tampons et affichage ───────────────────────────────────────────────── */

static void draw(struct out *o);

static void on_release(void *data, struct wl_buffer *wl) {
    struct buf *b = data; (void)wl;
    b->busy = 0;
    if (b->o->dirty && !b->o->frame) draw(b->o);
}
static const struct wl_buffer_listener buf_listener = { .release = on_release };

static void buf_free(struct buf *b) {
    if (b->wl) { wl_buffer_destroy(b->wl); munmap(b->px, b->size); }
    memset(b, 0, sizeof *b);
}

static int buf_make(struct buf *b, struct out *o, int w, int h) {
    buf_free(b);
    size_t size = (size_t)w * h * 4;
    int fd = memfd_create("quickSoundWave", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return 0; }
    void *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (px == MAP_FAILED) { close(fd); return 0; }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    b->px = px; b->size = size; b->w = w; b->h = h; b->o = o;
    wl_buffer_add_listener(b->wl, &buf_listener, b);
    return 1;
}

static void on_frame(void *data, struct wl_callback *cb, uint32_t t) {
    struct out *o = data; (void)t;
    wl_callback_destroy(cb);
    o->frame = NULL;
    if (o->dirty) draw(o);
}
static const struct wl_callback_listener frame_listener = { .done = on_frame };

static void draw(struct out *o) {
    if (!o->ls || o->width <= 0 || o->height <= 0) return;
    struct buf *b = !o->b[0].busy ? &o->b[0] : !o->b[1].busy ? &o->b[1] : NULL;
    if (!b) { o->dirty = 1; return; }
    int w = o->width * o->scale, h = o->height * o->scale;
    if ((b->w != w || b->h != h) && !buf_make(b, o, w, h)) return;
    render(b);
    o->dirty = 0;
    b->busy = 1;
    wl_surface_set_buffer_scale(o->surf, o->scale);
    wl_surface_attach(o->surf, b->wl, 0, 0);
    wl_surface_damage(o->surf, 0, 0, o->width, o->height);
    if (o->frame) wl_callback_destroy(o->frame);
    o->frame = wl_surface_frame(o->surf);
    wl_callback_add_listener(o->frame, &frame_listener, o);
    wl_surface_commit(o->surf);
}

static void redraw_all(void) {
    for (int i = 0; i < MAX_OUT; i++) {
        if (!outs[i].ls) continue;
        if (outs[i].frame) outs[i].dirty = 1;
        else draw(&outs[i]);
    }
}

/* ─── Surfaces (une par écran) ───────────────────────────────────────────── */

static void surface_destroy(struct out *o) {
    if (o->frame) wl_callback_destroy(o->frame);
    if (o->ls) zwlr_layer_surface_v1_destroy(o->ls);
    if (o->surf) wl_surface_destroy(o->surf);
    buf_free(&o->b[0]); buf_free(&o->b[1]);
    o->frame = NULL; o->ls = NULL; o->surf = NULL; o->width = o->height = 0;
}

static void on_configure(void *data, struct zwlr_layer_surface_v1 *ls,
                         uint32_t serial, uint32_t w, uint32_t h) {
    struct out *o = data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    o->width = w; o->height = h;
    draw(o);
}
static void on_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)ls; surface_destroy(data);
}
static const struct zwlr_layer_surface_v1_listener ls_listener = {
    .configure = on_configure, .closed = on_closed };

static uint32_t anchor(void) {
    return ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
           (bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
}

static void surface_create(struct out *o) {
    o->surf = wl_compositor_create_surface(comp);
    o->ls = zwlr_layer_shell_v1_get_layer_surface(shell, o->surf, o->wl,
            ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "quickSoundWave");
    zwlr_layer_surface_v1_add_listener(o->ls, &ls_listener, o);
    zwlr_layer_surface_v1_set_size(o->ls, 0, WAVE_H);
    zwlr_layer_surface_v1_set_anchor(o->ls, anchor());
    zwlr_layer_surface_v1_set_exclusive_zone(o->ls, -1);
    struct wl_region *empty = wl_compositor_create_region(comp);   /* clics traversants */
    wl_surface_set_input_region(o->surf, empty);
    wl_region_destroy(empty);
    wl_surface_commit(o->surf);
}

/* ─── Registre ───────────────────────────────────────────────────────────── */

static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
        int32_t ph, int32_t sp, const char *mk, const char *md, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)tr;
}
static void o_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)f; (void)w; (void)h; (void)r;
}
static void o_scale(void *d, struct wl_output *wl, int32_t s) {
    (void)wl; ((struct out *)d)->scale = s;
}
static void o_done(void *d, struct wl_output *wl) {
    struct out *o = d; (void)wl;
    if (!comp || !shm || !shell) return;
    if (!o->surf) surface_create(o);
    else draw(o);
}
static const struct wl_output_listener out_listener = {
    .geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale };

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
                       const char *iface, uint32_t ver) {
    (void)d;
    if (!strcmp(iface, wl_compositor_interface.name) && ver >= 3)
        comp = wl_registry_bind(r, name, &wl_compositor_interface, 3);
    else if (!strcmp(iface, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
        shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
    else if (!strcmp(iface, wl_output_interface.name) && ver >= 2) {
        for (int i = 0; i < MAX_OUT; i++) {
            if (outs[i].wl) continue;
            outs[i].name = name; outs[i].scale = 1;
            outs[i].wl = wl_registry_bind(r, name, &wl_output_interface, 2);
            wl_output_add_listener(outs[i].wl, &out_listener, &outs[i]);
            break;
        }
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
    (void)d; (void)r;
    for (int i = 0; i < MAX_OUT; i++)
        if (outs[i].wl && outs[i].name == name) {
            surface_destroy(&outs[i]);
            wl_output_destroy(outs[i].wl);
            memset(&outs[i], 0, sizeof outs[i]);
        }
}
static const struct wl_registry_listener reg_listener = {
    .global = reg_global, .global_remove = reg_remove };

/* ─── Config et couleurs ─────────────────────────────────────────────────── */

static int slurp(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t len = fread(out, 1, n - 1, f);
    out[len] = 0;
    fclose(f);
    return 1;
}

static void load_config(void) {
    char s[1024], *p, v[8];
    if (!slurp(cfg_path, s, sizeof s)) return;
    if ((p = strstr(s, "\"position\"")) && sscanf(p + 10, " : \"%7[a-z]\"", v) == 1) {
        if (!strcmp(v, "top")) bottom = 0;
        else if (!strcmp(v, "bottom")) bottom = 1;
    }
    int f;
    if ((p = strstr(s, "\"fps\"")) && sscanf(p + 5, " : %d", &f) == 1 && f > 0)
        fps = f > 240 ? 240 : f;
}

static void color(const char *s, const char *key, uint32_t *dst) {
    size_t n = strlen(key);
    for (const char *p = s; (p = strstr(p, key)); p += n) {
        unsigned v;
        if ((p == s || strchr(" \t\n{,", p[-1])) && sscanf(p + n, " \"#%6x\"", &v) == 1) {
            *dst = v;
            return;
        }
    }
}

static void load_colors(void) {
    static char s[16384];
    if (!slurp(col_path, s, sizeof s)) return;
    color(s, "primary:", &c_pri);
    color(s, "secondary:", &c_sec);
    color(s, "surfaceDim:", &c_dim);
}

static long long stamp(const char *path) {
    struct stat st;
    if (stat(path, &st)) return 0;
    return st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

/* ─── cava ───────────────────────────────────────────────────────────────── */

static pid_t cava_pid;
static int cava_fd = -1;

static void cava_stop(void) {
    if (cava_fd >= 0) close(cava_fd);
    cava_fd = -1;
    if (cava_pid > 0) { kill(cava_pid, SIGTERM); waitpid(cava_pid, NULL, 0); }
    cava_pid = 0;
}

static void cava_start(void) {
    char path[4096];
    const char *run = getenv("XDG_RUNTIME_DIR");
    snprintf(path, sizeof path, "%s/quickSoundWave-cava.conf", run ? run : "/tmp");
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "[general]\nbars = %d\nframerate = %d\nautosens = 1\nsleep_timer = 5\n"
               "[input]\nmethod = pulse\n"
               "[output]\nmethod = raw\nraw_target = /dev/stdout\ndata_format = ascii\n"
               "ascii_max_range = 1000\nbar_delimiter = 59\n"
               "[smoothing]\nmonstercat = 1.5\nwaves = 0\ngravity = 100\nnoise_reduction = 0.20\n",
            BARS, fps);
    fclose(f);
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return;
    cava_pid = fork();
    if (cava_pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        dup2(p[1], STDOUT_FILENO);
        execlp("cava", "cava", "-p", path, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (cava_pid < 0) { close(p[0]); return; }
    cava_fd = p[0];
}

/* lisse une ligne "12;40;...;" ; renvoie 1 si l'image change */
static int cava_line(char *s) {
    int changed = 0;
    for (int i = 0; i < BARS; i++) {
        char *end;
        float v = strtof(s, &end) / 1000;
        if (end == s) break;
        float d = (v - bars[i]) * 0.3f;
        if (d > 0.0005f || d < -0.0005f) { bars[i] += d; changed = 1; }
        s = *end == ';' ? end + 1 : end;
    }
    return changed;
}

static void cava_read(void) {
    static char acc[4096]; static size_t len;
    ssize_t n = read(cava_fd, acc + len, sizeof acc - 1 - len);
    if (n <= 0) { cava_stop(); len = 0; return; }
    len += n;
    acc[len] = 0;
    char *line = acc, *nl;
    int changed = 0;
    while ((nl = strchr(line, '\n'))) {
        *nl = 0;
        changed |= cava_line(line);
        line = nl + 1;
    }
    len -= line - acc;
    memmove(acc, line, len);
    if (len == sizeof acc - 1) len = 0;
    if (changed) redraw_all();
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    if (!home) return 1;
    if (argc > 1) snprintf(cfg_path, sizeof cfg_path, "%s", argv[1]);
    else snprintf(cfg_path, sizeof cfg_path, "%s/.config/quickSoundWave/config.json", home);
    snprintf(col_path, sizeof col_path, "%s/.cache/matugen/quickSoundWave-colors.js", home);
    load_config();
    load_colors();

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) { fputs("pas de session Wayland\n", stderr); return 1; }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !shell) { fputs("wlr-layer-shell indisponible\n", stderr); return 1; }
    wl_display_roundtrip(dpy);

    cava_start();
    long long t_cfg = stamp(cfg_path), t_col = stamp(col_path);
    time_t last = time(NULL);

    for (;;) {
        while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
        wl_display_flush(dpy);
        struct pollfd fds[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { cava_fd, POLLIN, 0 } };
        int r = poll(fds, 2, 1000);
        if (r > 0 && (fds[0].revents & POLLIN)) wl_display_read_events(dpy);
        else wl_display_cancel_read(dpy);
        if (r > 0 && (fds[0].revents & (POLLERR | POLLHUP))) break;
        if (wl_display_dispatch_pending(dpy) < 0) break;
        if (r > 0 && fds[1].revents) cava_read();

        time_t now = time(NULL);
        if (now == last) continue;
        last = now;                       /* une fois par seconde */
        long long a = stamp(cfg_path), b = stamp(col_path);
        if (a != t_cfg) {
            int old_fps = fps, old_bottom = bottom;
            t_cfg = a;
            load_config();
            if (bottom != old_bottom) {
                for (int i = 0; i < MAX_OUT; i++)
                    if (outs[i].ls) zwlr_layer_surface_v1_set_anchor(outs[i].ls, anchor());
                redraw_all();
            }
            if (fps != old_fps) cava_stop();
        }
        if (b != t_col) { t_col = b; load_colors(); redraw_all(); }
        if (cava_fd < 0) { cava_stop(); cava_start(); }
    }
    cava_stop();
    return 0;
}
