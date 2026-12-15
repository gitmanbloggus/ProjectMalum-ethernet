/*
 * Project Malum -- malum_gpud: the GPU process behind WindowServer's Metal plug-in.
 *
 * Receives the Metal command stream of malum_gpu_proto.h and runs it on the Pi 5's V3D 7.1 through the HakiOS/DarwinTV
 * Metal-over-Gallium library (air_metal.c, MIT, Copyright (c) 2026 HakiOS contributors) and Mesa's v3d driver.
 *
 *   malum_gpud LIB.metallib MANIFEST        (LIB: QuartzCore's default.metallib; MANIFEST: rwa/mk_manifest.py's output)
 *
 * The plug-in is arm64e and freestanding and cannot link Mesa, which is why this is a process of its own.
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <time.h>
#include <mach/arm/thread_status.h>

#include "air_metal.h"
#include "nir_air.h"
#include "util/ralloc.h"
#include "malum_gpu_proto.h"

/* ---- manifest -------------------------------------------------------------------------------------------------- */
struct spec {
    char name[96], base[64];
    struct rwa_constant c[96];
    unsigned nc;
    void *bc;
    size_t bcsize;
};
static struct spec specs[512];
static unsigned nspecs;

struct pipe_ent {
    char label[160];
    struct spec *v, *fs;
    struct rwa_render_shape shape;
};
static struct pipe_ent pipes[512];
static unsigned npipes;

enum pipeline_state { PIPE_QUEUED, PIPE_BUILDING, PIPE_READY };

struct rcache {
    const struct pipe_ent *pipeline;
    unsigned fmt;
    enum pipeline_state state;
    int requested, warm;
    int qpu_cold; /* refused until prewarm_xghfc_qpu has put its QPU code in the disk cache */
    struct rwa_render *r;
    struct rwa_render_info info;
    struct rwa_texture_decl td[16]; /* the fragment stage's textures, as the module declares them */
    unsigned ntd;
    char why[600];
};
static struct rcache rcaches[512];
static unsigned nrcache, nwarm;
static pthread_mutex_t pipeline_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pipeline_work = PTHREAD_COND_INITIALIZER;

/* RWA takes this lock during the Gallium phase of creation. AIR translation can run beside drawing. */
static pthread_mutex_t pipe_lock = PTHREAD_MUTEX_INITIALIZER;
/* Set on a thread working on a device of its own (prewarm_xghfc_qpu): that device's context is not
 * the one draws use, so its creations do not take the drawing context's lock. */
static __thread int pipe_private;
static void pipe_enter(void) {
    if (!pipe_private) pthread_mutex_lock(&pipe_lock);
}
static void pipe_leave(void) {
    if (!pipe_private) pthread_mutex_unlock(&pipe_lock);
}

static unsigned hexval(const char *h, uint8_t *out) {
    unsigned n = (unsigned)strlen(h) / 2;
    if (n > 32) n = 32;
    for (unsigned i = 0; i < n; i++) {
        unsigned v = 0;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
    return n;
}

static struct spec *find_spec(const char *name) {
    for (unsigned i = 0; i < nspecs; i++)
        if (!strcmp(specs[i].name, name)) return &specs[i];
    return NULL;
}

static int load_manifest(const char *libpath, const char *manifest) {
    int fd = open(libpath, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        perror(libpath);
        return -1;
    }
    void *data = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (data == MAP_FAILED) {
        perror("mmap");
        return -1;
    }
    void *ctx = ralloc_context(NULL);
    struct air_metallib lib;
    const char *err = NULL;
    if (!air_metallib_parse(ctx, data, (size_t)st.st_size, &lib, &err)) {
        printf("metallib: %s\n", err ? err : "?");
        return -1;
    }
    FILE *f = fopen(manifest, "r");
    if (!f) {
        perror(manifest);
        return -1;
    }
    static char line[8192];
    while (fgets(line, sizeof line, f)) {
        char *tok[160];
        unsigned nt = 0;
        for (char *p = strtok(line, " \r\n"); p && nt < 160; p = strtok(NULL, " \r\n"))
            tok[nt++] = p;
        if (!nt) continue;
        if (tok[0][0] == 'S' && nt >= 3 && nspecs < 512) {
            struct spec *s = &specs[nspecs++];
            snprintf(s->name, sizeof s->name, "%s", tok[1]);
            snprintf(s->base, sizeof s->base, "%s", tok[2]);
            for (unsigned i = 3; i < nt && s->nc < 96; i++) {
                char *eq = strchr(tok[i], '=');
                if (!eq) continue;
                *eq = 0;
                s->c[s->nc].index = (unsigned)atoi(tok[i]);
                s->c[s->nc].size = hexval(eq + 1, s->c[s->nc].bytes);
                s->nc++;
            }
            const struct air_metallib_function *fn = NULL;
            for (unsigned i = 0; i < lib.num_functions; i++)
                if (lib.functions[i].name && !strcmp(lib.functions[i].name, s->base)) fn = &lib.functions[i];
            if (fn) {
                s->bcsize = fn->bitcode_size;
                s->bc = malloc(s->bcsize);
                memcpy(s->bc, fn->bitcode, s->bcsize);
                rwa_constants_register(s->bc, s->bcsize, s->c, s->nc);
            }
        } else if (tok[0][0] == 'P' && nt >= 5 && npipes < 512) {
            struct spec *v = find_spec(tok[2]), *fs = find_spec(tok[3]);
            if (!v || !fs || !v->bc || !fs->bc) continue;
            struct pipe_ent *pe = &pipes[npipes++];
            memset(pe, 0, sizeof *pe);
            snprintf(pe->label, sizeof pe->label, "%s", tok[1]);
            pe->v = v;
            pe->fs = fs;
            struct rwa_render_shape *shape = &pe->shape;
            shape->color_format[0] = (unsigned)atoi(tok[4]);
            shape->color_count = 1;
            shape->sample_count = 1;
            if (nt >= 12 && atoi(tok[5])) {
                shape->color_blend_count = 1;
                shape->color_blend[0] =
                    (struct rwa_color_blend){.blending_enabled = 1,
                                             .rgb_blend_operation = (unsigned)atoi(tok[6]),
                                             .alpha_blend_operation = (unsigned)atoi(tok[6]),
                                             .source_rgb_blend_factor = (unsigned)atoi(tok[7]),
                                             .destination_rgb_blend_factor = (unsigned)atoi(tok[8]),
                                             .source_alpha_blend_factor = (unsigned)atoi(tok[9]),
                                             .destination_alpha_blend_factor = (unsigned)atoi(tok[10]),
                                             .write_mask = (unsigned)atoi(tok[11])};
            }
            for (unsigned i = 12; i < nt; i++) {
                unsigned a, b, c, d;
                if (tok[i][0] == 'a' && sscanf(tok[i] + 1, "%u:%u:%u:%u", &a, &b, &c, &d) == 4 &&
                    a < RWA_MAX_VERTEX_ATTRIBUTES && d < RWA_MAX_VERTEX_BUFFERS)
                    shape->vertex_attribute[a] =
                        (struct rwa_vertex_attribute){.format = b, .offset = c, .buffer_index = d};
                else if (tok[i][0] == 'l' && sscanf(tok[i] + 1, "%u:%u:%u:%u", &a, &b, &c, &d) == 4 &&
                         a < RWA_MAX_VERTEX_BUFFERS)
                    shape->vertex_layout[a] =
                        (struct rwa_vertex_layout){.stride = b, .step_function = c, .step_rate = d};
            }
        }
    }
    fclose(f);
    /* Also load SkyLight's unlabeled compositor shaders (SimpleTextureFragment / SimpleColorFragment)
     * so WindowServer's final offscreen->display IOSurface blit stays on the V3D GPU. */
    const char *sl_path = "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/"
                          "SkyLightShaders.air64.metallib";
    int sfd = open(sl_path, O_RDONLY);
    struct stat sst;
    if (sfd >= 0 && fstat(sfd, &sst) == 0 && sst.st_size > 0) {
        void *sdata = mmap(NULL, (size_t)sst.st_size, PROT_READ, MAP_PRIVATE, sfd, 0);
        if (sdata != MAP_FAILED) {
            struct air_metallib slib;
            const char *serr = NULL;
            if (air_metallib_parse(ctx, sdata, (size_t)sst.st_size, &slib, &serr)) {
                const char *sl_fns[] = {"SimpleVertex", "SimpleTextureFragment", "SimpleColorVertex",
                                        "SimpleColorFragment"};
                for (unsigned k = 0; k < 4 && nspecs < 512; k++) {
                    if (find_spec(sl_fns[k])) continue;
                    const struct air_metallib_function *fn = NULL;
                    for (unsigned i = 0; i < slib.num_functions; i++)
                        if (slib.functions[i].name && !strcmp(slib.functions[i].name, sl_fns[k]))
                            fn = &slib.functions[i];
                    if (fn) {
                        struct spec *sp = &specs[nspecs++];
                        snprintf(sp->name, sizeof sp->name, "%s", sl_fns[k]);
                        snprintf(sp->base, sizeof sp->base, "%s", sl_fns[k]);
                        sp->bcsize = fn->bitcode_size;
                        sp->bc = malloc(sp->bcsize);
                        memcpy(sp->bc, fn->bitcode, sp->bcsize);
                    }
                }
                const struct {
                    const char *lbl, *vn, *fn;
                    int blend;
                } sl_pipes[] = {
                    {"@skylight.SimpleTextureFragment", "SimpleVertex", "SimpleTextureFragment", 0},
                    {"@skylight.SimpleTextureFragment.blend", "SimpleVertex", "SimpleTextureFragment", 1},
                    {"@skylight.SimpleColorFragment", "SimpleColorVertex", "SimpleColorFragment", 0},
                    {"@skylight.SimpleColorFragment.blend", "SimpleColorVertex", "SimpleColorFragment", 1},
                };
                for (unsigned k = 0; k < 4 && npipes < 512; k++) {
                    struct spec *sv = find_spec(sl_pipes[k].vn), *sf = find_spec(sl_pipes[k].fn);
                    if (!sv || !sf || !sv->bc || !sf->bc) continue;
                    struct pipe_ent *pe = &pipes[npipes++];
                    memset(pe, 0, sizeof *pe);
                    snprintf(pe->label, sizeof pe->label, "%s", sl_pipes[k].lbl);
                    pe->v = sv;
                    pe->fs = sf;
                    pe->shape.color_count = 1;
                    pe->shape.color_format[0] = 115;
                    pe->shape.sample_count = 1;
                    if (sl_pipes[k].blend) {
                        pe->shape.color_blend_count = 1;
                        pe->shape.color_blend[0] =
                            (struct rwa_color_blend){.blending_enabled = 1,
                                                     .rgb_blend_operation = 0,
                                                     .alpha_blend_operation = 0,
                                                     .source_rgb_blend_factor = 1,
                                                     .destination_rgb_blend_factor = 5,
                                                     .source_alpha_blend_factor = 1,
                                                     .destination_alpha_blend_factor = 5,
                                                     .write_mask = 15};
                    }
                    pe->shape.vertex_attribute[0] =
                        (struct rwa_vertex_attribute){.format = 29, .offset = 0, .buffer_index = 0};
                    pe->shape.vertex_attribute[1] =
                        (struct rwa_vertex_attribute){.format = 29, .offset = 8, .buffer_index = 0};
                    pe->shape.vertex_layout[0] =
                        (struct rwa_vertex_layout){.stride = 16, .step_function = 1, .step_rate = 1};
                }
            }
        }
    }
    if (sfd >= 0) close(sfd);
    printf("manifest: %u specs, %u pipelines\n", nspecs, npipes);
    return 0;
}

/* ---- device state ----------------------------------------------------------------------------------------------- */
static struct rwa_device *dev;

struct tex {
    uint64_t id, parent_id;
    struct rwa_texture *t;
    unsigned w, h, fmt, bpp, sw;
    int rt, is_view, no_rt;
    uint64_t last_use;
    unsigned dx0, dy0, dx1, dy1;
};
static void dirty_full(struct tex *t) {
    t->dx0 = 0;
    t->dy0 = 0;
    t->dx1 = t->w;
    t->dy1 = t->h;
}
static void dirty_add(struct tex *t, long x, long y, long w, long h) {
    long x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (long)t->w) x1 = t->w;
    if (y1 > (long)t->h) y1 = t->h;
    if (x1 <= x || y1 <= y) return;
    if (t->dx1 <= t->dx0 || t->dy1 <= t->dy0) {
        t->dx0 = (unsigned)x;
        t->dy0 = (unsigned)y;
        t->dx1 = (unsigned)x1;
        t->dy1 = (unsigned)y1;
        return;
    }
    if ((unsigned)x < t->dx0) t->dx0 = (unsigned)x;
    if ((unsigned)y < t->dy0) t->dy0 = (unsigned)y;
    if ((unsigned)x1 > t->dx1) t->dx1 = (unsigned)x1;
    if ((unsigned)y1 > t->dy1) t->dy1 = (unsigned)y1;
}
static struct tex texs[2048];
static unsigned ntex;
static uint64_t frame_no;
static uint32_t client_caps;
static uint64_t textures_released;
static int dirty_since_finish;

static struct tex *tex_find(uint64_t id) {
    for (unsigned i = 0; i < ntex; i++)
        if (texs[i].id == id) return &texs[i];
    return NULL;
}

static unsigned fmt_bpp(unsigned fmt) {
    switch (fmt) {
    case 1:
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
        return 1;
    case 20:
    case 22:
    case 23:
    case 24:
    case 25:
    case 30:
    case 31:
    case 32:
    case 33:
    case 34:
    case 40:
    case 41:
    case 42:
    case 43:
        return 2;
    case 110:
    case 112:
    case 113:
    case 114:
    case 115:
    case 550:
    case 551:
        return 8;
    case 123:
    case 124:
    case 125:
        return 16;
    default:
        return 4;
    }
}

static void finish(void) {
    char why[300] = "";
    if (dirty_since_finish && rwa_finish(dev, why, sizeof why)) printf("finish: %s\n", why);
    dirty_since_finish = 0;
}

static void tex_drop(struct tex *e) {
    uint64_t dropped_id = e->id;
    finish();
    rwa_texture_destroy(e->t);
    *e = texs[--ntex];
    /* Drop any child texture views referencing the dropped backing resource. */
    for (unsigned i = 0; i < ntex;) {
        if (texs[i].is_view && texs[i].parent_id == dropped_id) {
            rwa_texture_destroy(texs[i].t);
            texs[i] = texs[--ntex];
        } else {
            i++;
        }
    }
}

static struct tex *tex_make(uint64_t id, unsigned w, unsigned h, unsigned fmt, int rt, char *why, size_t ws) {
    if (ntex >= 2048) {
        snprintf(why, ws, "texture table full");
        return NULL;
    }
    int no_rt = (!rt && fmt == 1u) ? 1 : 0;
    struct rwa_texture_shape sh = {.pixel_format = fmt,
                                   .type = 2,
                                   .width = w,
                                   .height = h,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = no_rt ? 1u : (1u | 4u)};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, ws);
    if (!t && !rt && !no_rt) {
        sh.usage = 1u;
        no_rt = 1;
        t = rwa_texture_create(dev, &sh, why, ws);
    }
    if (!t) return NULL;
    struct tex *e = &texs[ntex++];
    memset(e, 0, sizeof *e);
    e->id = id;
    e->t = t;
    e->w = w;
    e->h = h;
    e->fmt = fmt;
    e->bpp = fmt_bpp(fmt);
    e->rt = rt;
    e->no_rt = no_rt;
    e->last_use = frame_no;
    return e;
}

static uint64_t tex_bytes(void) {
    uint64_t n = 0;
    for (unsigned i = 0; i < ntex; i++)
        if (!texs[i].is_view) n += (uint64_t)texs[i].w * texs[i].h * texs[i].bpp;
    return n;
}

static void evict(void) {
    const uint64_t limit = 700ull << 20, target = 500ull << 20;
    /* Legacy clients never send releases. A negotiated client retains texture
     * IDs across presents, including render targets reused by later passes. */
    if ((client_caps & MG_CAP_TEX_RELEASE) || tex_bytes() < limit) return;
    while (tex_bytes() > target) {
        struct tex *old = NULL;
        for (unsigned i = 0; i < ntex; i++)
            if (texs[i].last_use + 2 < frame_no && (!old || texs[i].last_use < old->last_use)) old = &texs[i];
        if (!old) break;
        tex_drop(old);
    }
}

/* ---- upload pool: one ring of big buffers per frame, so a draw does not make a buffer object per argument --------------- */
struct pool_buf {
    struct rwa_buffer *b;
    size_t cap, used;
};
static struct pool_buf pool[64];
static unsigned npool;
static struct rwa_buffer *oversize[64];
static unsigned noversize;
#define POOL_BUF (4u << 20)

static int pool_alloc(const void *bytes, size_t len, struct rwa_buffer **out, size_t *off) {
    char why[300] = "";
    if (!len) return -1;
    size_t need = (len + 255) & ~(size_t)255;
    if (need > POOL_BUF) {
        if (noversize >= 64) return -1;
        struct rwa_buffer *b = rwa_buffer_create(dev, need, why, sizeof why);
        if (!b) return -1;
        memcpy(rwa_buffer_map(b), bytes, len);
        oversize[noversize++] = b;
        *out = b;
        *off = 0;
        return 0;
    }
    for (unsigned i = 0; i <= npool; i++) {
        if (i == npool) {
            if (npool >= 64) return -1;
            pool[npool].b = rwa_buffer_create(dev, POOL_BUF, why, sizeof why);
            if (!pool[npool].b) return -1;
            pool[npool].cap = POOL_BUF;
            pool[npool].used = 0;
            npool++;
        }
        if (pool[i].used + need <= pool[i].cap) {
            memcpy((uint8_t *)rwa_buffer_map(pool[i].b) + pool[i].used, bytes, len);
            *out = pool[i].b;
            *off = pool[i].used;
            pool[i].used += need;
            return 0;
        }
    }
    return -1;
}

static void pool_reset(void) {
    for (unsigned i = 0; i < npool; i++)
        pool[i].used = 0;
    for (unsigned i = 0; i < noversize; i++)
        rwa_buffer_destroy(oversize[i]);
    noversize = 0;
}

/* ---- draw accounting --------------------------------------------------------------------------------------------- */
static unsigned n_draws, n_ok, n_refused;
static int logged_drawn;
static char sentences[32][220];
static unsigned sentence_n[32], nsent;

static void note(const char *label, const char *why) {
    char key[220];
    snprintf(key, sizeof key, "%.60s: %.150s", label, why);
    for (unsigned i = 0; i < nsent; i++)
        if (!strcmp(sentences[i], key)) {
            sentence_n[i]++;
            return;
        }
    if (nsent < 32) {
        snprintf(sentences[nsent], sizeof sentences[0], "%s", key);
        sentence_n[nsent++] = 1;
        printf("refusal: %s\n", key);
    }
}

/* ---- messages ----------------------------------------------------------------------------------------------------- */
static void on_pass(const struct mg_pass *m, const uint8_t *init) {
    char why[600] = "";
    struct tex *e = tex_find(m->id);
    int fresh = 0;
    if (e && (e->w != m->w || e->h != m->h || e->fmt != m->fmt || e->no_rt)) {
        tex_drop(e);
        e = NULL;
    }
    if (!e) {
        e = tex_make(m->id, m->w, m->h, m->fmt, 1, why, sizeof why);
        fresh = 1;
        if (!e) {
            printf("pass target %ux%u fmt %u: %s\n", m->w, m->h, m->fmt, why);
            return;
        }
    }
    e->rt = 1;
    e->last_use = frame_no;
    if (fresh || m->load != 1) {
        dirty_full(e);
        if (e->is_view) {
            struct tex *par = tex_find(e->parent_id);
            if (par) dirty_full(par);
        }
    }
    struct rwa_texture *const col[1] = {e->t};
    float c4[1][4] = {{m->clear[0], m->clear[1], m->clear[2], m->clear[3]}};
    if (m->load == 2 || (fresh && !(m->load == 1 && m->init_len))) {
        if (m->load != 2) memset(c4, 0, sizeof c4);
        if (rwa_clear_pass(col, 1, 1, c4, NULL, NULL, NULL, why, sizeof why)) printf("pass clear: %s\n", why);
        dirty_since_finish = 1;
    } else if (init && m->init_len >= (size_t)m->pitch * m->h) {
        unsigned o3[3] = {0, 0, 0}, s3[3] = {m->w, m->h, 1};
        if (rwa_texture_write(e->t, 0, 0, o3, s3, init, m->pitch, why, sizeof why))
            printf("pass init: %s\n", why);
    }
}

static void on_tex(const struct mg_tex *m, const uint8_t *bytes) {
    char why[600] = "";
    unsigned sw = m->sw == 0x05040302u ? 0 : m->sw;
    struct tex *e = tex_find(m->id);
    if (e && (e->w != m->w || e->h != m->h || e->fmt != m->fmt || e->rt || e->is_view)) {
        tex_drop(e);
        e = NULL;
    }
    if (e) finish(); /* queued draws must not see the new contents */
    if (!e) {
        evict();
        e = tex_make(m->id, m->w, m->h, m->fmt, 0, why, sizeof why);
    }
    if (!e) {
        note("texture create", why);
        return;
    }
    e->last_use = frame_no;
    if (e->sw != sw) {
        rwa_texture_set_swizzle(e->t, sw);
        e->sw = sw;
    }
    unsigned o3[3] = {0, 0, 0}, s3[3] = {m->w, m->h, 1};
    if (rwa_texture_write(e->t, 0, 0, o3, s3, bytes, m->pitch, why, sizeof why)) note("texture write", why);
}

static void on_tex_view(const struct mg_tex_view *m) {
    char why[600] = "";
    unsigned sw = m->sw == 0x05040302u ? 0 : m->sw;
    struct tex *parent = tex_find(m->parent_id);
    if (!parent) {
        note("texture view", "parent texture not found");
        return;
    }
    unsigned eff_fmt = m->fmt ? m->fmt : parent->fmt;
    struct tex *e = tex_find(m->id);
    if (e && e->is_view && e->parent_id == m->parent_id && e->fmt == eff_fmt && e->sw == sw) {
        e->last_use = frame_no;
        parent->last_use = frame_no;
        return;
    }
    if (e) {
        tex_drop(e);
        parent = tex_find(m->parent_id);
        if (!parent) return;
    }
    if (ntex >= 2048) {
        note("texture view", "texture table full");
        return;
    }
    struct rwa_texture *vt = rwa_texture_view_swizzle(parent->t, eff_fmt, sw, why, sizeof why);
    if (!vt) {
        note("texture view", why);
        return;
    }
    e = &texs[ntex++];
    memset(e, 0, sizeof *e);
    e->id = m->id;
    e->parent_id = m->parent_id;
    e->t = vt;
    e->w = parent->w;
    e->h = parent->h;
    e->fmt = eff_fmt;
    e->bpp = fmt_bpp(eff_fmt);
    e->sw = sw;
    e->rt = parent->rt;
    e->is_view = 1;
    e->last_use = frame_no;
    parent->last_use = frame_no;
}

static struct rwa_sampler *dflt_sampler(void) {
    static struct rwa_sampler *s;
    if (!s) {
        char why[300] = "";
        struct rwa_sampler_state ss = {.address = {0, 0, 0},
                                       .min_filter = 1,
                                       .mag_filter = 1,
                                       .mip_filter = 0,
                                       .compare_function = 0,
                                       .max_anisotropy = 1,
                                       .normalized_coordinates = 1,
                                       .lod_min = 0,
                                       .lod_max = 1000};
        s = rwa_sampler_create(dev, &ss, why, sizeof why);
    }
    return s;
}

/* SkyLight's SimpleVertex passes pixel coordinates (0..W, 0..H) to SimpleTextureFragment for
 * swapchain damage-copy blits; binding a normalized sampler clamps every x>=1,y>=1 to (1,1),
 * painting every copied rect with the bottom-right corner pixel of the screen. */
static struct rwa_sampler *pixel_sampler(void) {
    static struct rwa_sampler *s;
    if (!s) {
        char why[300] = "";
        struct rwa_sampler_state ss = {.address = {0, 0, 0},
                                       .min_filter = 1,
                                       .mag_filter = 1,
                                       .mip_filter = 0,
                                       .compare_function = 0,
                                       .max_anisotropy = 1,
                                       .normalized_coordinates = 0,
                                       .lod_min = 0,
                                       .lod_max = 0};
        s = rwa_sampler_create(dev, &ss, why, sizeof why);
    }
    return s;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static const struct pipe_ent *find_pipeline(const char *label) {
    for (unsigned i = 0; i < npipes; i++)
        if (!strcmp(pipes[i].label, label)) return &pipes[i];
    return NULL;
}

/* The entries never move, and the worker alone writes build results before publishing PIPE_READY. */
static struct rcache *pipeline_slot(const struct pipe_ent *pipeline, unsigned fmt) {
    for (unsigned i = 0; i < nrcache; i++)
        if (rcaches[i].pipeline == pipeline && rcaches[i].fmt == fmt) return &rcaches[i];
    if (nrcache == sizeof rcaches / sizeof *rcaches) return NULL;
    struct rcache *rc = &rcaches[nrcache++];
    rc->pipeline = pipeline;
    rc->fmt = fmt;
    rc->state = PIPE_QUEUED;
    return rc;
}

static struct rcache *render_for(const struct pipe_ent *pipeline, unsigned fmt, const char **why) {
    pthread_mutex_lock(&pipeline_lock);
    struct rcache *rc = pipeline_slot(pipeline, fmt);
    if (!rc) {
        *why = "pipeline table full";
    } else if (rc->state != PIPE_READY) {
        rc->requested = 1;
        pthread_cond_signal(&pipeline_work);
        *why = "pipeline build pending";
        rc = NULL;
    } else if (!rc->r) {
        *why = rc->why;
        rc = NULL;
    } else if (rc->qpu_cold) {
        *why = "QPU prewarm pending";
        rc = NULL;
    }
    pthread_mutex_unlock(&pipeline_lock);
    return rc;
}

static void build_pipeline(struct rcache *rc) {
    const struct pipe_ent *pe = rc->pipeline;
    const char *label = pe->label;
    struct rwa_render_shape shape = pe->shape;
    shape.color_format[0] = rc->fmt;
    double t0 = now_ms();
    rc->r = rwa_render_create(dev, pe->v->bc, pe->v->bcsize, pe->v->base, pe->fs->bc, pe->fs->bcsize,
                              pe->fs->base, &shape, &rc->info, rc->why, sizeof rc->why);
    double dt = now_ms() - t0;
    if (dt > 500) printf("pipeline %s fmt %u: %.0f ms\n", label, rc->fmt, dt);
    if (rc->r) {
        char w2[400] = "";
        if (rwa_module_textures(dev, pe->fs->bc, pe->fs->bcsize, pe->fs->base, rc->td, 16, &rc->ntd, w2,
                                sizeof w2)) {
            printf("textures of %s: %s\n", label, w2);
            rc->ntd = 0;
        }
    }
}

static struct rcache *queued_pipeline(void) {
    struct rcache *warm = NULL;
    for (unsigned i = 0; i < nrcache; i++) {
        struct rcache *rc = &rcaches[i];
        if (rc->state != PIPE_QUEUED) continue;
        if (rc->requested) return rc;
        if (!warm) warm = rc;
    }
    return warm;
}

/* The Xghfc uber-shaders, whose V3D QPU compile takes about two minutes on a cold disk cache. */
static const struct {
    const char *label;
    unsigned fmt;
} xghfc_targets[] = {
    {"com.apple.coreanimation.PBGRA_Xghfc", 80},
    {"com.apple.coreanimation.PRGhA_Xghfc", 115},
};

static void xghfc_qpu_ready(unsigned k) {
    const struct pipe_ent *pe = find_pipeline(xghfc_targets[k].label);
    if (!pe) return;
    pthread_mutex_lock(&pipeline_lock);
    struct rcache *rc = pipeline_slot(pe, xghfc_targets[k].fmt);
    if (rc) rc->qpu_cold = 0;
    pthread_mutex_unlock(&pipeline_lock);
}

static void prewarm_xghfc_qpu(void);
static void *pipeline_worker(void *unused) {
    (void)unused;
    unsigned warmed = 0, refused = 0;
    double start = now_ms();
    pthread_mutex_lock(&pipeline_lock);
    for (;;) {
        struct rcache *rc = queued_pipeline();
        if (!rc) {
            pthread_cond_wait(&pipeline_work, &pipeline_lock);
            continue;
        }
        rc->state = PIPE_BUILDING;
        pthread_mutex_unlock(&pipeline_lock);
        build_pipeline(rc);
        if (rc->warm) {
            if (rc->r)
                warmed++;
            else {
                refused++;
                printf("warm %s fmt %u: %s\n", rc->pipeline->label, rc->fmt, rc->why);
            }
            if (warmed + refused == nwarm) {
                printf("warmed %u pipelines (%u refused) in %.1f s\n", warmed, refused,
                       (now_ms() - start) / 1e3);
                pthread_mutex_lock(&pipeline_lock);
                rc->state = PIPE_READY;
                pthread_mutex_unlock(&pipeline_lock);
                prewarm_xghfc_qpu();
                pthread_mutex_lock(&pipeline_lock);
                continue;
            }
        }
        pthread_mutex_lock(&pipeline_lock);
        rc->state = PIPE_READY;
    }
    return NULL;
}

static int start_pipeline_worker(void) {
    for (unsigned i = 0; i < npipes; i++) {
        const struct pipe_ent *pe = find_pipeline(pipes[i].label);
        unsigned fmt = pipes[i].shape.color_format[0] ? pipes[i].shape.color_format[0] : 80;
        pipeline_slot(pe, fmt)->warm = 1; /* at most npipes entries, fewer than the cache capacity */
    }
    for (unsigned k = 0; k < 2; k++) {
        const struct pipe_ent *pe = find_pipeline(xghfc_targets[k].label);
        struct rcache *rc = pe ? pipeline_slot(pe, xghfc_targets[k].fmt) : NULL;
        if (rc) rc->qpu_cold = 1;
    }
    nwarm = nrcache;
    pthread_t worker;
    int error = pthread_create(&worker, NULL, pipeline_worker, NULL);
    if (error) {
        fprintf(stderr, "pipeline worker: %s\n", strerror(error));
        return -1;
    }
    return 0;
}

/* What a declared slot gets when CoreAnimation bound nothing the daemon has, or bound a 2D texture where the shader wants
 * another kind (the plug-in only sends 2D ones): a transparent 1x1 for 2D, and for 3D a 2x2x2 cube whose corners are
 * their own coordinates -- with linear filtering that is the identity, so a colour LUT the daemon lacks changes nothing. */
static struct rwa_buffer *dummy_buf(void) {
    static struct rwa_buffer *b;
    if (b) return b;
    char why[300] = "";
    b = rwa_buffer_create(dev, 131072, why, sizeof why);
    if (b)
        memset(rwa_buffer_map(b), 0, 131072);
    else
        printf("dummy buffer: %s\n", why);
    return b;
}

static struct rwa_texture *dummy_tex(unsigned type, unsigned element);
static struct rwa_sampler *dflt_sampler(void);

/* Puts the QPU code of the Xghfc pipelines in Mesa's disk cache before CoreAnimation draws with them:
 * a 0-pixel draw (vb[0][0] = 1.0f sends VfxXgh down its NaN-clip path) makes v3d compile the variant
 * and store it. It runs on a device of its own, outside pipe_lock, because the compile happens inside
 * the draw: on the drawing context it held pipe_lock for ~2 minutes, every client request queued
 * behind it, and WindowServer dropped the connection at the plug-in's 60 s IPC timeout. The draws of
 * these pipelines are refused (CPU-composited) until then (qpu_cold); the drawing context's first
 * draw then loads the variant from the disk cache, which is shared by file across the two screens.
 * Closing the private device waits for the cache writes. */
static void prewarm_xghfc_qpu(void) {
    char why[512] = "";
    pipe_private = 1;
    struct rwa_device *pdev = rwa_device_open(why, sizeof why);
    if (!pdev) {
        printf("prewarm: no private device, Xghfc compiles at its first draw: %s\n", why);
        pipe_private = 0;
        for (unsigned k = 0; k < 2; k++)
            xghfc_qpu_ready(k);
        return;
    }
    struct rwa_buffer *db = rwa_buffer_create(pdev, 131072, why, sizeof why);
    if (db) memset(rwa_buffer_map(db), 0, 131072);
    struct rwa_sampler_state ss = {.address = {0, 0, 0},
                                   .min_filter = 1,
                                   .mag_filter = 1,
                                   .mip_filter = 0,
                                   .compare_function = 0,
                                   .max_anisotropy = 1,
                                   .normalized_coordinates = 1,
                                   .lod_min = 0,
                                   .lod_max = 1000};
    struct rwa_sampler *smp = rwa_sampler_create(pdev, &ss, why, sizeof why);
    struct rwa_texture *dtex[2][3] = {{NULL}}; /* [2D, 3D][float, int, uint], as dummy_tex makes them */
    for (unsigned k = 0; k < 2; k++) {
        const struct pipe_ent *pe = find_pipeline(xghfc_targets[k].label);
        if (!pe || !db || !smp) {
            xghfc_qpu_ready(k);
            continue;
        }
        double t0 = now_ms();
        struct rwa_render_shape shape = pe->shape;
        shape.color_format[0] = xghfc_targets[k].fmt;
        struct rwa_render_info info;
        memset(&info, 0, sizeof info);
        struct rwa_render *r =
            rwa_render_create(pdev, pe->v->bc, pe->v->bcsize, pe->v->base, pe->fs->bc, pe->fs->bcsize,
                              pe->fs->base, &shape, &info, why, sizeof why);
        struct rwa_texture_decl td[16];
        unsigned ntd = 0;
        if (r && rwa_module_textures(pdev, pe->fs->bc, pe->fs->bcsize, pe->fs->base, td, 16, &ntd, why,
                                     sizeof why))
            ntd = 0;
        struct rwa_texture_shape sh = {.pixel_format = xghfc_targets[k].fmt,
                                       .type = 2,
                                       .width = 4,
                                       .height = 4,
                                       .depth = 1,
                                       .array_length = 1,
                                       .mip_levels = 1,
                                       .sample_count = 1,
                                       .usage = 1 | 4};
        struct rwa_texture *rt = r ? rwa_texture_create(pdev, &sh, why, sizeof why) : NULL;
        struct rwa_buffer *vb0 = rt ? rwa_buffer_create(pdev, 4096, why, sizeof why) : NULL;
        if (vb0) {
            uint32_t *w = (uint32_t *)rwa_buffer_map(vb0);
            memset(w, 0, 4096);
            w[0] = 0x3f800000u;
            struct rwa_buffer *vbufs[16] = {0}, *fbufs[16] = {0};
            struct rwa_buffer_bind vtab[16], ftab[16];
            memset(vtab, 0, sizeof vtab);
            memset(ftab, 0, sizeof ftab);
            unsigned nvb = info.vertex_buffers > 16 ? 16 : info.vertex_buffers;
            unsigned nfb = info.fragment_buffers > 16 ? 16 : info.fragment_buffers;
            for (unsigned i = 0; i < nvb; i++) {
                vbufs[i] = i == 0 ? vb0 : db;
                vtab[i].buffer = vbufs[i];
            }
            for (unsigned i = 0; i < nfb; i++) {
                fbufs[i] = db;
                ftab[i].buffer = db;
            }
            struct rwa_texture *ftex[32] = {0};
            unsigned nft = 0;
            for (unsigned j = 0; j < ntd; j++) {
                unsigned ix = td[j].index, type = td[j].type_known ? td[j].type : 2;
                if (ix >= 32 || (type != 2 && type != 7)) continue;
                unsigned ti = type == 7, ei = td[j].element == RWA_ELEMENT_INT    ? 1
                                              : td[j].element == RWA_ELEMENT_UINT ? 2
                                                                                  : 0;
                if (!dtex[ti][ei]) {
                    unsigned n = ti ? 2 : 1;
                    struct rwa_texture_shape ds = {.pixel_format = ei == 1   ? 74
                                                                   : ei == 2 ? 73
                                                                             : 70,
                                                   .type = type,
                                                   .width = n,
                                                   .height = n,
                                                   .depth = ti ? 2 : 1,
                                                   .array_length = 1,
                                                   .mip_levels = 1,
                                                   .sample_count = 1,
                                                   .usage = 1};
                    dtex[ti][ei] = rwa_texture_create(pdev, &ds, why, sizeof why);
                }
                ftex[ix] = dtex[ti][ei];
                if (ix + 1 > nft) nft = ix + 1;
            }
            struct rwa_sampler *fsmp[16] = {0};
            unsigned ns = info.fragment_samplers > 16 ? 16 : info.fragment_samplers;
            for (unsigned i = 0; i < ns; i++)
                fsmp[i] = smp;
            struct rwa_texture *const col[1] = {rt};
            struct rwa_draw d;
            memset(&d, 0, sizeof d);
            d.color = col;
            d.color_count = 1;
            d.primitive = 3;
            d.vertex_count = 3;
            d.instance_count = 1;
            d.vertex.buffers = vbufs;
            d.vertex.buffer_count = nvb;
            d.fragment.buffers = fbufs;
            d.fragment.buffer_count = nfb;
            d.fragment.textures = ftex;
            d.fragment.texture_count = nft;
            d.fragment.samplers = fsmp;
            d.fragment.sampler_count = ns;
            d.vertex_buffer_table = vtab;
            d.vertex_buffer_table_count = nvb;
            d.fragment_buffer_table = ftab;
            d.fragment_buffer_table_count = nfb;
            if (rwa_render_draw(r, &d, why, sizeof why) || rwa_finish(pdev, why, sizeof why))
                printf("prewarm %s fmt %u: %s\n", xghfc_targets[k].label, xghfc_targets[k].fmt, why);
            else
                printf("prewarmed QPU %s fmt %u in %.0f ms\n", xghfc_targets[k].label, xghfc_targets[k].fmt,
                       now_ms() - t0);
        } else {
            printf("prewarm %s fmt %u: %s\n", xghfc_targets[k].label, xghfc_targets[k].fmt, why);
        }
        if (vb0) rwa_buffer_destroy(vb0);
        if (rt) rwa_texture_destroy(rt);
        if (r) rwa_render_destroy(r);
    }
    for (unsigned i = 0; i < 2; i++)
        for (unsigned j = 0; j < 3; j++)
            if (dtex[i][j]) rwa_texture_destroy(dtex[i][j]);
    if (smp) rwa_sampler_destroy(smp);
    if (db) rwa_buffer_destroy(db);
    rwa_device_close(pdev);
    pipe_private = 0;
    /* only now, with the cache writes done, can the drawing context find the variants */
    for (unsigned k = 0; k < 2; k++)
        xghfc_qpu_ready(k);
}

static struct rwa_texture *dummy_tex(unsigned type, unsigned element) {
    static struct rwa_texture *cache[2][3];
    unsigned ti = type == 7 ? 1 : 0, ei = element == RWA_ELEMENT_INT    ? 1
                                          : element == RWA_ELEMENT_UINT ? 2
                                                                        : 0;
    if (type != 2 && type != 7) return NULL;
    if (cache[ti][ei]) return cache[ti][ei];
    char why[400] = "";
    unsigned fmt = ei == 1 ? 74 : ei == 2 ? 73 : 70; /* RGBA8Sint, RGBA8Uint, RGBA8Unorm */
    unsigned n = ti ? 2 : 1;
    struct rwa_texture_shape sh = {.pixel_format = fmt,
                                   .type = type,
                                   .width = n,
                                   .height = n,
                                   .depth = ti ? 2 : 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = 1};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, sizeof why);
    if (!t) {
        printf("dummy texture type %u: %s\n", type, why);
        return NULL;
    }
    uint8_t px[2 * 2 * 2 * 4];
    memset(px, 0, sizeof px);
    if (ti)
        for (unsigned z = 0; z < 2; z++)
            for (unsigned y = 0; y < 2; y++)
                for (unsigned x = 0; x < 2; x++) {
                    uint8_t *q = px + ((z * 2 + y) * 2 + x) * 4;
                    q[0] = x ? 255 : 0;
                    q[1] = y ? 255 : 0;
                    q[2] = z ? 255 : 0;
                    q[3] = 255;
                }
    unsigned o3[3] = {0, 0, 0}, s3[3] = {n, n, ti ? 2 : 1};
    if (rwa_texture_write(t, 0, 0, o3, s3, px, n * 4, why, sizeof why))
        printf("dummy texture write: %s\n", why);
    return cache[ti][ei] = t;
}

static void draw_ready(const struct mg_draw *m, const uint8_t *data, struct tex *rt, struct rcache *rc) {
    char why[1024] = "";
    const struct pipe_ent *pe = rc->pipeline;

    int is_stream[16] = {0};
    unsigned nstreams = 0;
    for (unsigned k = 0; k < RWA_MAX_VERTEX_ATTRIBUTES; k++)
        if (pe->shape.vertex_attribute[k].format && pe->shape.vertex_attribute[k].buffer_index < 16) {
            unsigned bi = pe->shape.vertex_attribute[k].buffer_index;
            is_stream[bi] = 1;
            if (bi + 1 > nstreams) nstreams = bi + 1;
        }
    struct rwa_buffer *vbufs[16] = {0}, *fbufs[16] = {0};
    struct rwa_buffer_bind vtab[16], ftab[16];
    struct rwa_vertex_stream streams[16];
    memset(vtab, 0, sizeof vtab);
    memset(ftab, 0, sizeof ftab);
    memset(streams, 0, sizeof streams);
    unsigned nvb = 0, nfb = 0;
    const uint8_t *p = data;
    for (unsigned i = 0; i < 16; i++) {
        if (m->vb_len[i]) {
            struct rwa_buffer *b;
            size_t off;
            if (pool_alloc(p, m->vb_len[i], &b, &off)) {
                n_refused++;
                note(m->label, "upload pool exhausted");
                return;
            }
            if (is_stream[i]) {
                streams[i].buffer = b;
                streams[i].offset = off;
            } else {
                vbufs[i] = b;
                vtab[i].buffer = b;
                vtab[i].offset = off;
                nvb = i + 1;
            }
            p += m->vb_len[i];
        }
    }
    for (unsigned i = 0; i < 16; i++) {
        if (m->fb_len[i]) {
            struct rwa_buffer *b;
            size_t off;
            if (pool_alloc(p, m->fb_len[i], &b, &off)) {
                n_refused++;
                note(m->label, "upload pool exhausted");
                return;
            }
            fbufs[i] = b;
            ftab[i].buffer = b;
            ftab[i].offset = off;
            nfb = i + 1;
            p += m->fb_len[i];
        }
    }
    unsigned need_vb = rc->info.vertex_buffers > 16 ? 16 : rc->info.vertex_buffers;
    unsigned need_fb = rc->info.fragment_buffers > 16 ? 16 : rc->info.fragment_buffers;
    for (unsigned i = 0; i < need_vb; i++) {
        if (!is_stream[i] && !vbufs[i]) {
            struct rwa_buffer *db = dummy_buf();
            if (db) {
                vbufs[i] = db;
                vtab[i].buffer = db;
                vtab[i].offset = 0;
                if (i + 1 > nvb) nvb = i + 1;
            }
        }
    }
    for (unsigned i = 0; i < need_fb; i++) {
        if (!fbufs[i]) {
            struct rwa_buffer *db = dummy_buf();
            if (db) {
                fbufs[i] = db;
                ftab[i].buffer = db;
                ftab[i].offset = 0;
                if (i + 1 > nfb) nfb = i + 1;
            }
        }
    }
    struct rwa_buffer *ib = NULL;
    size_t ibo = 0;
    if (m->indexed) {
        if (!m->ib_len || pool_alloc(p, m->ib_len, &ib, &ibo)) {
            n_refused++;
            note(m->label, "index data missing");
            return;
        }
        p += m->ib_len;
    }
    struct rwa_texture *ftex[32] = {0};
    unsigned nft = 0;
    for (unsigned i = 0; i < 32; i++) {
        if (!m->ft_kind[i]) continue;
        struct tex *t = tex_find(m->ft_id[i]);
        if (t) {
            ftex[i] = t->t;
            nft = i + 1;
            t->last_use = frame_no;
            if (t->is_view) {
                struct tex *par = tex_find(t->parent_id);
                if (par) par->last_use = frame_no;
            }
        }
    }
    for (unsigned k = 0; k < rc->ntd; k++) {
        unsigned ix = rc->td[k].index;
        if (ix >= 32) continue;
        unsigned ty = rc->td[k].type_known ? rc->td[k].type : 2;
        if (ftex[ix] && ty == 2) continue;
        struct rwa_texture *dt = dummy_tex(ty, rc->td[k].element);
        if (!dt) {
            n_refused++;
            note(m->label, "a texture slot of a kind the daemon cannot stand in for");
            return;
        }
        ftex[ix] = dt;
        if (ix + 1 > nft) nft = ix + 1;
    }
    struct rwa_sampler *fsmp[16] = {0};
    unsigned ns = rc->info.fragment_samplers > 16 ? 16 : rc->info.fragment_samplers;
    struct rwa_sampler *smp =
        !strncmp(m->label, "@skylight.SimpleTextureFragment", 31) ? pixel_sampler() : dflt_sampler();
    for (unsigned i = 0; i < ns; i++)
        fsmp[i] = smp;

    struct rwa_texture *const col[1] = {rt->t};
    struct rwa_draw d;
    memset(&d, 0, sizeof d);
    d.color = col;
    d.color_count = 1;
    d.primitive = m->prim;
    d.vertex_start = m->indexed ? 0 : m->start;
    d.vertex_count = m->count;
    d.instance_count = m->inst ? m->inst : 1;
    d.vertex.buffers = vbufs;
    d.vertex.buffer_count = nvb;
    d.fragment.buffers = fbufs;
    d.fragment.buffer_count = nfb;
    d.fragment.textures = ftex;
    d.fragment.texture_count = nft;
    d.fragment.samplers = fsmp;
    d.fragment.sampler_count = ns;
    d.vertex_streams = streams;
    d.vertex_stream_count = nstreams;
    d.vertex_buffer_table = vtab;
    d.vertex_buffer_table_count = nvb;
    d.fragment_buffer_table = ftab;
    d.fragment_buffer_table_count = nfb;
    if (m->indexed) {
        d.index_buffer = ib;
        d.index_type = m->itype;
        d.index_buffer_offset = ibo;
        d.base_vertex = m->base_vertex;
    }
    if (m->has_vp) d.viewport = m->vp;
    if (m->has_sc) d.scissor = m->sc;
    double td = now_ms();
    if (rwa_render_draw(rc->r, &d, why, sizeof why)) {
        n_refused++;
        note(m->label, why);
        return;
    }
    td = now_ms() - td;
    if (td > 200) printf("slow draw %s fmt %u: %.0f ms\n", m->label, rt->fmt, td);
    dirty_since_finish = 1;
    n_ok++;
    if (m->has_sc)
        dirty_add(rt, m->sc[0], m->sc[1], m->sc[2], m->sc[3]);
    else if (m->has_vp)
        dirty_add(rt, (long)m->vp[0], (long)m->vp[1], (long)m->vp[2], (long)m->vp[3]);
    else
        dirty_full(rt);
    if (rt->is_view) {
        struct tex *par = tex_find(rt->parent_id);
        if (par) {
            if (m->has_sc)
                dirty_add(par, m->sc[0], m->sc[1], m->sc[2], m->sc[3]);
            else if (m->has_vp)
                dirty_add(par, (long)m->vp[0], (long)m->vp[1], (long)m->vp[2], (long)m->vp[3]);
            else
                dirty_full(par);
        }
    }
}

static void on_draw(const struct mg_draw *m, const uint8_t *data) {
    n_draws++;
    struct tex *rt = tex_find(m->rt_id);
    if (!rt) {
        n_refused++;
        note(m->label, "no render target");
        return;
    }
    const struct pipe_ent *pe = find_pipeline(m->label);
    if (!pe) {
        n_refused++;
        note(m->label, "no pipeline in the manifest");
        return;
    }
    const char *why;
    struct rcache *rc = render_for(pe, rt->fmt, &why);
    if (!rc) {
        n_refused++;
        note(m->label, why);
        return;
    }
    pipe_enter();
    draw_ready(m, data, rt, rc);
    pipe_leave();
}

static uint8_t *fb_map;
static unsigned char *rb_buf;
static size_t rb_cap;

static float half_to_f(uint16_t h) {
    unsigned e = (h >> 10) & 31, mnt = h & 1023;
    if (h & 0x8000) return 0.0f;
    if (e == 0) return mnt * (1.0f / 16777216.0f);
    if (e == 31) return 1.0f;
    union {
        uint32_t u;
        float f;
    } u = {.u = ((e + 112u) << 23) | (mnt << 13)};
    return u.f;
}

static void on_present(const struct mg_present *m, struct mg_reply *rep) {
    char why[300] = "";
    memset(rep, 0, sizeof *rep);
    finish();
    rep->draws = n_draws;
    rep->drawn = n_ok;
    rep->refused = n_refused;
    n_draws = n_ok = n_refused = 0;
    struct tex *e = tex_find(m->id);
    frame_no++;
    if (!e) {
        rep->status = 1;
        return;
    }
    e->last_use = frame_no;
    unsigned x = m->x, y = m->y, w = m->dw, h = m->dh;
    if (!w || !h) {
        if (e->dx1 <= e->dx0 || e->dy1 <= e->dy0) {
            if (frame_no == 1 || rep->draws)
                printf("present #%llu: %ux%u unchanged; draws %u ok %u refused %u; %u textures %lluMB, %llu "
                       "released\n",
                       (unsigned long long)frame_no, e->w, e->h, rep->draws, rep->drawn, rep->refused, ntex,
                       (unsigned long long)(tex_bytes() >> 20), (unsigned long long)textures_released);
            pool_reset();
            evict();
            return;
        } /* nothing changed: status 0, no pixels */
        x = e->dx0;
        y = e->dy0;
        w = e->dx1 - e->dx0;
        h = e->dy1 - e->dy0;
    }
    e->dx0 = e->dy0 = e->dx1 = e->dy1 = 0;
    if (x >= e->w || y >= e->h) {
        rep->status = 3;
        return;
    }
    if (x + w > e->w) w = e->w - x;
    if (y + h > e->h) h = e->h - y;
    if ((size_t)(x + w) * e->bpp > MG_FB_STRIDE || y + h > MG_FB_ROWS) {
        rep->status = 4;
        return;
    }
    size_t need = (size_t)w * h * e->bpp;
    if (need > rb_cap) {
        free(rb_buf);
        rb_buf = malloc(need);
        rb_cap = rb_buf ? need : 0;
    }
    if (!rb_buf) {
        rep->status = 5;
        return;
    }
    unsigned o3[3] = {x, y, 0}, s3[3] = {w, h, 1};
    if (rwa_texture_read(e->t, 0, 0, o3, s3, rb_buf, w * e->bpp, why, sizeof why)) {
        printf("present read: %s\n", why);
        rep->status = 6;
        return;
    }
    /* raw texels in the target's own format, at the target's position: the plug-in writes them back into the drawable,
     * which the display (IOMFB) composes from */
    for (unsigned r = 0; r < h; r++)
        memcpy(fb_map + (size_t)(y + r) * MG_FB_STRIDE + (size_t)x * e->bpp, rb_buf + (size_t)r * w * e->bpp,
               (size_t)w * e->bpp);
    rep->x = x;
    rep->y = y;
    rep->w = w;
    rep->h = h;
    if ((rep->drawn && !logged_drawn) || (frame_no % 30) == 1)
        printf("present #%llu: %ux%u rect %u,%u %ux%u; draws %u ok %u refused %u; %u textures %lluMB, %llu "
               "released\n",
               (unsigned long long)frame_no, e->w, e->h, x, y, w, h, rep->draws, rep->drawn, rep->refused,
               ntex, (unsigned long long)(tex_bytes() >> 20), (unsigned long long)textures_released);
    if (rep->drawn) logged_drawn = 1;
    pool_reset();
    evict();
}

static void reset_state(void) {
    finish();
    while (ntex) {
        rwa_texture_destroy(texs[--ntex].t);
    }
    pool_reset();
    textures_released = 0;
    n_draws = n_ok = n_refused = 0;
    logged_drawn = 0;
    printf("client connected: state reset\n");
}

/* ---- transport ---------------------------------------------------------------------------------------------------- */
static int read_full(int fd, void *buf, size_t n) {
    uint8_t *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p = buf;
    while (n) {
        ssize_t r = write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int dispatch(const struct mg_hdr *h, uint8_t *buf, struct mg_reply *rep) {
    int reply = 0;
    switch (h->type) {
    case MG_HELLO: {
        if (h->len != 0 && h->len != sizeof client_caps) return -1;
        client_caps = 0;
        if (h->len) memcpy(&client_caps, buf, sizeof client_caps);
        client_caps &= (MG_CAP_TEX_RELEASE | MG_CAP_TEX_VIEW);
        printf("client hello (texture release %s, texture view %s)\n",
               (client_caps & MG_CAP_TEX_RELEASE) ? "enabled" : "disabled",
               (client_caps & MG_CAP_TEX_VIEW) ? "enabled" : "disabled");
        memset(rep, 0, sizeof *rep);
        rep->draws = client_caps;
        reply = 1;
        break;
    }
    case MG_TEX_RELEASE: {
        uint64_t id;
        if (!(client_caps & MG_CAP_TEX_RELEASE) || h->len != sizeof id) return -1;
        memcpy(&id, buf, sizeof id);
        struct tex *e = tex_find(id);
        if (e) {
            tex_drop(e);
            textures_released++;
        }
        break;
    }
    case MG_TEX_VIEW: {
        struct mg_tex_view mv;
        if (!(client_caps & MG_CAP_TEX_VIEW) || h->len != sizeof mv) return -1;
        memcpy(&mv, buf, sizeof mv);
        on_tex_view(&mv);
        break;
    }
    case MG_PASS:
        if (h->len >= sizeof(struct mg_pass)) on_pass((struct mg_pass *)buf, buf + sizeof(struct mg_pass));
        break;
    case MG_TEX:
        if (h->len >= sizeof(struct mg_tex)) {
            struct mg_tex *t = (struct mg_tex *)buf;
            if (h->len >= sizeof *t + t->len) on_tex(t, buf + sizeof *t);
        }
        break;
    case MG_DRAW:
        if (h->len >= sizeof(struct mg_draw)) {
            const struct mg_draw *draw = (const struct mg_draw *)buf;
            size_t need = (size_t)draw->ib_len + sizeof *draw;
            for (unsigned i = 0; i < 16; i++)
                need += (size_t)draw->vb_len[i] + draw->fb_len[i];
            if (need > h->len || !memchr(draw->label, 0, sizeof draw->label)) return -1;
            on_draw(draw, buf + sizeof *draw);
        }
        break;
    case MG_PRESENT:
        if (h->len >= sizeof(struct mg_present)) {
            on_present((struct mg_present *)buf, rep);
            reply = 1;
        }
        break;
    default:
        break;
    }
    return reply;
}

/* Keep MG_REQ open for nonblocking client opens until the first request has bytes.
 * Then let client close (including a partial packet) produce EOF on the real reader. */
static int serve(int rfd, int fd, int keeper) {
    static uint8_t *buf;
    static size_t cap;
    struct pollfd request = {.fd = rfd, .events = POLLIN};
    int ready;
    do {
        ready = poll(&request, 1, -1);
    } while (ready < 0 && errno == EINTR);
    close(keeper);
    if (ready < 0 || !(request.revents & POLLIN)) return 0;
    int reset_pending = 0;
    for (;;) {
        struct mg_hdr h;
        if (read_full(rfd, &h, sizeof h)) return 0;
        if (h.magic != MG_MAGIC || h.len > (96u << 20)) {
            printf("bad request header (magic %08x len %u)\n", h.magic, h.len);
            return 1;
        }
        if (h.len > cap) {
            free(buf);
            buf = malloc(h.len);
            cap = buf ? h.len : 0;
            if (!buf) return 1;
        }
        if (h.len && read_full(rfd, buf, h.len)) return 0;
        struct mg_reply rep;
        int reply;
        if (h.type == MG_HELLO) {
            /* Answer without waiting on compilation. Discard old GPU resources before the next command. */
            reply = dispatch(&h, buf, &rep);
            reset_pending = 1;
        } else {
            if (reset_pending) {
                pipe_enter();
                reset_state();
                pipe_leave();
                reset_pending = 0;
            }
            if (h.type != MG_DRAW) pipe_enter();
            reply = dispatch(&h, buf, &rep);
            if (h.type != MG_DRAW) pipe_leave();
        }
        if (reply < 0) return 1;
        if (reply) {
            struct mg_hdr rh = {MG_MAGIC, MG_REPLY, sizeof rep, h.seq};
            if (write_full(fd, &rh, sizeof rh) || write_full(fd, &rep, sizeof rep)) return 0;
        }
    }
}

static void crash(int sig, siginfo_t *si, void *uc) {
    char b[240];
    const ucontext_t *u = uc;
    const _STRUCT_ARM_THREAD_STATE64 *r = &u->uc_mcontext->__ss;
    int n = snprintf(b, sizeof b, "\nCRASH sig=%d addr=%p pc=%p lr=%p\n", sig, si->si_addr,
                     (void *)arm_thread_state64_get_pc(*r), (void *)arm_thread_state64_get_lr(*r));
    write(1, b, (size_t)n);
    void *bt[40];
    int k = backtrace(bt, 40);
    backtrace_symbols_fd(bt, k, 1);
    _exit(128 + sig);
}

static int open_listener(void) {
    unlink(MG_REQ);
    unlink(MG_REP);
    if (mkfifo(MG_REQ, 0666) || mkfifo(MG_REP, 0666)) {
        perror("mkfifo");
        return -1;
    }
    chmod(MG_REQ, 0666);
    chmod(MG_REP, 0666);
    int keeper = open(MG_REQ, O_RDWR);
    if (keeper < 0) perror(MG_REQ);
    return keeper;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 3) {
        fprintf(stderr, "usage: malum_gpud LIB.metallib MANIFEST\n");
        return 2;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    unlink(MG_SOCK);
    int keeper = open_listener();
    if (keeper < 0) return 1;

    if (!getenv("MESA_SHADER_CACHE_DIR")) {
        mkdir("/private/var/malum", 0777);
        mkdir("/private/var/malum/shader_cache", 0777);
        setenv("MESA_SHADER_CACHE_DIR", "/private/var/malum/shader_cache", 0);
    }
    char why[512] = "";
    dev = rwa_device_open(why, sizeof why);
    if (!dev) {
        printf("device_open: %s\n", why);
        return 1;
    }
    printf("device: %s\n", rwa_device_name(dev));
    if (load_manifest(argv[1], argv[2])) return 1;

    int ffd = open(MG_FB, O_RDWR | O_CREAT, 0666);
    if (ffd < 0 || ftruncate(ffd, MG_FB_SIZE)) {
        perror(MG_FB);
        return 1;
    }
    fchmod(ffd, 0666);
    fb_map = mmap(NULL, MG_FB_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, ffd, 0);
    if (fb_map == MAP_FAILED) {
        perror("mmap fb");
        return 1;
    }

    close(ffd);
    rwa_set_pipe_lock(pipe_enter, pipe_leave);
    if (start_pipeline_worker()) return 1;
    printf("listening on %s / %s\n", MG_REQ, MG_REP);
    for (;;) {
        int rq = open(MG_REQ, O_RDONLY);
        if (rq < 0) {
            perror(MG_REQ);
            return 1;
        }
        int rp;
        do {
            rp = open(MG_REP, O_WRONLY);
        } while (rp < 0 && errno == EINTR);
        if (rp < 0) {
            perror(MG_REP);
            return 1;
        }
        printf("client connected\n");
        int broken = serve(rq, rp, keeper);
        close(rp);
        close(rq);
        if (broken) {
            printf("request stream broken; reopening FIFOs\n");
            keeper = open_listener();
        } else {
            printf("client gone\n");
            keeper = open(MG_REQ, O_RDWR);
            if (keeper < 0) perror(MG_REQ);
        }
        if (keeper < 0) return 1;
    }
}
