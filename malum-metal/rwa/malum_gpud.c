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

/* IOSurface sharing: keeps large WindowServer surfaces out of the request FIFO. */
typedef const void *MalumIOSurfaceRef;
extern MalumIOSurfaceRef IOSurfaceLookup(uint32_t surface_id);
extern void CFRelease(MalumIOSurfaceRef obj);
extern void *IOSurfaceGetBaseAddress(MalumIOSurfaceRef s);
extern void *IOSurfaceGetBaseAddressOfPlane(MalumIOSurfaceRef s, size_t plane);
extern size_t IOSurfaceGetWidth(MalumIOSurfaceRef s);
extern size_t IOSurfaceGetHeight(MalumIOSurfaceRef s);
extern size_t IOSurfaceGetBytesPerRow(MalumIOSurfaceRef s);
extern size_t IOSurfaceGetWidthOfPlane(MalumIOSurfaceRef s, size_t plane);
extern size_t IOSurfaceGetHeightOfPlane(MalumIOSurfaceRef s, size_t plane);
extern size_t IOSurfaceGetBytesPerRowOfPlane(MalumIOSurfaceRef s, size_t plane);
extern size_t IOSurfaceGetPlaneCount(MalumIOSurfaceRef s);
extern size_t IOSurfaceGetAllocSize(MalumIOSurfaceRef s);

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
    /* Observed sampler_is_32b masks (manifest token m=hex[,hex...]); 0 entries prewarm all-16. */
    unsigned tmasks[8];
    unsigned ntm;
};
static struct pipe_ent pipes[512];
static unsigned npipes;

enum pipeline_state { PIPE_QUEUED, PIPE_BUILDING, PIPE_READY };

struct rcache {
    const struct pipe_ent *pipeline;
    unsigned fmt;
    enum pipeline_state state;
    int requested, warm;
    int qpu_cold; /* refused until prewarm_all_pipelines has compiled the shader variants */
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
/* The FIFOs appear only once all pipelines and the Xghfc QPU prewarm are ready, so the plug-in's first
 * frame cannot be a half-refused mix of GPU and CPU-composited draws. */
static pthread_mutex_t warm_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t warm_cond = PTHREAD_COND_INITIALIZER;
static int warm_complete;

/* RWA takes this lock during the Gallium phase of creation. AIR translation can run beside drawing. */
static pthread_mutex_t pipe_lock = PTHREAD_MUTEX_INITIALIZER;
static void pipe_enter(void) {
    pthread_mutex_lock(&pipe_lock);
}
static void pipe_leave(void) {
    pthread_mutex_unlock(&pipe_lock);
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
                else if (tok[i][0] == 'm' && tok[i][1] == '=') {
                    char *q = tok[i] + 2;
                    while (*q && pe->ntm < 8) {
                        char *end = NULL;
                        unsigned long v = strtoul(q, &end, 16);
                        if (end == q) break;
                        pe->tmasks[pe->ntm++] = (unsigned)v;
                        if (*end != ',') break;
                        q = end + 1;
                    }
                }
            }
        }
    }
    fclose(f);
    /* MetalPerformanceShaders' MPSImage kernels (sum_rgba_columns/rows) are called by
     * CoreAnimation for blur accumulators but live in their own metallib on the system. */
    {
        const char *mps_path = "/System/Library/Frameworks/MetalPerformanceShaders.framework/Versions/A/"
                               "Frameworks/MPSImage.framework/Resources/default.metallib";
        int mfd = open(mps_path, O_RDONLY);
        struct stat mst;
        if (mfd >= 0 && fstat(mfd, &mst) == 0 && mst.st_size > 0) {
            void *mdata = mmap(NULL, (size_t)mst.st_size, PROT_READ, MAP_PRIVATE, mfd, 0);
            if (mdata != MAP_FAILED) {
                struct air_metallib mlib;
                const char *merr = NULL;
                if (air_metallib_parse(ctx, mdata, (size_t)mst.st_size, &mlib, &merr)) {
                    for (unsigned k = 0; k < nspecs; k++) {
                        struct spec *sp = &specs[k];
                        if (sp->bc) continue;
                        const struct air_metallib_function *fn = NULL;
                        for (unsigned i = 0; i < mlib.num_functions; i++)
                            if (mlib.functions[i].name && !strcmp(mlib.functions[i].name, sp->base))
                                fn = &mlib.functions[i];
                        if (fn) {
                            sp->bcsize = fn->bitcode_size;
                            sp->bc = malloc(sp->bcsize);
                            if (sp->bc) {
                                memcpy(sp->bc, fn->bitcode, sp->bcsize);
                                rwa_constants_register(sp->bc, sp->bcsize, sp->c, sp->nc);
                            }
                        }
                    }
                } else {
                    printf("MPSImage metallib: %s\n", merr ? merr : "?");
                }
                munmap(mdata, (size_t)mst.st_size);
            }
        }
        if (mfd >= 0) close(mfd);
    }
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
    unsigned usage;        /* resource bind flags the daemon actually created the texture with */
    unsigned usage_metal;  /* MTLTextureUsage bits from the plug-in descriptor, 0 if unspecified */
    unsigned mip_levels;
    unsigned mip_have_mask; /* bit i: level i has CPU-uploaded or GPU-rendered contents */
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

static struct tex *tex_make(uint64_t id, unsigned w, unsigned h, unsigned fmt, unsigned mip_levels,
                            int rt, int linear, unsigned usage_metal, char *why, size_t ws) {
    if (ntex >= 2048) {
        snprintf(why, ws, "texture table full");
        return NULL;
    }
    int no_rt = (!rt && fmt == 1u) ? 1 : 0;
    /* Keep the daemon's original permissive bind set: every colour texture can be sampled and
     * rendered into. Descriptor usage bits changed the resource bind flags for WindowServer's
     * blur/shadow targets and made some passes draw black, so the bind flags stay permissive;
     * the descriptor's value is tracked separately so MG_TEX updates do not recreate textures
     * whose descriptor usage did not change. */
    unsigned usage = no_rt ? 1u : (1u | 2u | 4u);
    if (!mip_levels) mip_levels = 1;
    /* Bit 30 is Malum's private linear-layout hint (rwa_metal / Mesa v3d): the drawable read back
     * every present is stored raster-order so the CPU read is a memcpy, not a tiled decode. */
    struct rwa_texture_shape sh = {.pixel_format = fmt,
                                   .type = 2,
                                   .width = w,
                                   .height = h,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = mip_levels,
                                   .sample_count = 1,
                                   .usage = usage | (linear ? (1u << 30) : 0u)};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, ws);
    if (!t && !no_rt) {
        sh.usage = 1u | 4u;
        t = rwa_texture_create(dev, &sh, why, ws);
    }
    if (!t && !rt && !no_rt) {
        sh.usage = 1u;
        no_rt = 1;
        t = rwa_texture_create(dev, &sh, why, ws);
    }
    if (!t && mip_levels > 1) {
        /* A render target with a mip chain the driver refused is better reported as the
         * refusal than silently collapsed to level 0. */
        return NULL;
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
    e->usage = usage;
    e->usage_metal = usage_metal & 0x3fu;
    e->mip_levels = mip_levels;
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

/* ---- per-draw upload arenas ----------------------------------------------------------------------------------------
 * Each draw gets its own rwa_buffer resource. Mesa's V3D driver records every bound SSBO as a write resource on
 * the current job; when the next draw reused the same shared pool buffer as a UBO, v3d_predraw_check_stage_inputs
 * flushed/submitted the previous job before drawing. That turned every CoreAnimation draw into a synchronous GPU
 * submission. Distinct per-draw resources let consecutive draws accumulate in one job. Slots are reused only
 * after the frame's finish in on_present(). */
struct draw_arena {
    struct rwa_buffer *b;
    size_t cap;
};
#define MAX_DRAW_ARENAS 4096
static struct draw_arena draw_arenas[MAX_DRAW_ARENAS];
static unsigned ndraw_arenas, arena_next;

static struct rwa_buffer *draw_buffer_begin(size_t need, uint8_t **map, char *why, size_t why_n) {
    if (arena_next >= MAX_DRAW_ARENAS) return NULL;
    unsigned idx = arena_next++;
    if (idx >= ndraw_arenas) {
        size_t cap = (need + 4095u) & ~(size_t)4095u;
        if (cap < 4096u) cap = 4096u;
        struct rwa_buffer *b = rwa_buffer_create(dev, cap, why, why_n);
        if (!b) return NULL;
        draw_arenas[idx].b = b;
        draw_arenas[idx].cap = cap;
        ndraw_arenas++;
    } else if (draw_arenas[idx].cap < need) {
        rwa_buffer_destroy(draw_arenas[idx].b);
        draw_arenas[idx].b = NULL;
        draw_arenas[idx].cap = 0;
        size_t cap = (need + 4095u) & ~(size_t)4095u;
        struct rwa_buffer *b = rwa_buffer_create(dev, cap, why, why_n);
        if (!b) return NULL;
        draw_arenas[idx].b = b;
        draw_arenas[idx].cap = cap;
    }
    *map = (uint8_t *)rwa_buffer_map(draw_arenas[idx].b);
    return draw_arenas[idx].b;
}

static size_t align256(size_t n) {
    return (n + 255u) & ~(size_t)255u;
}

static void pool_reset(void) {
    arena_next = 0;
}

/* ---- draw accounting --------------------------------------------------------------------------------------------- */
static unsigned n_draws, n_ok, n_refused;
static int logged_drawn;
static double frame_draw_ms, draw_ms_acc, finish_ms_acc, read_ms_acc, present_ms_acc;
static unsigned timed_frames;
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
static int glass_dbg_on;
static unsigned glass_dbg_pass, glass_dbg_draw;

static void on_pass(const struct mg_pass *m, const uint8_t *init) {
    char why[600] = "";
    struct tex *e = tex_find(m->id);
    int fresh = 0;
    unsigned target_mips = m->mip_levels ? m->mip_levels : 1;
    if (e && (e->w != m->w || e->h != m->h || e->fmt != m->fmt || e->no_rt ||
              (!e->is_view && e->mip_levels != target_mips))) {
        tex_drop(e);
        e = NULL;
    }
    if (!e) {
        e = tex_make(m->id, m->w, m->h, m->fmt, target_mips, 1,
                     (m->flags & MG_PASS_PRESENT_LINEAR) != 0, m->usage, why, sizeof why);
        fresh = 1;
        if (!e) {
            printf("pass target %ux%u fmt %u mips %u: %s\n", m->w, m->h, m->fmt, target_mips, why);
            return;
        }
    }
    static unsigned dbg_pass_n, dbg_mip_n;
    unsigned level = m->level, slice = m->slice;
    if (dbg_pass_n++ < 80 || ((target_mips > 1 || level || slice) && dbg_mip_n++ < 160))
        printf("pass#%u id=%llu %ux%u fmt=%u mips=%u level=%u slice=%u load=%u flags=%x usage=%x "
               "init=%u view=%d fresh=%d\n",
               dbg_pass_n, (unsigned long long)m->id, m->w, m->h, m->fmt, target_mips, level, slice,
               m->load, m->flags, m->usage, m->init_len, e->is_view, fresh);
    if (glass_dbg_on && glass_dbg_pass++ < 1200)
        printf("gpass#%u id=%llu %ux%u fmt=%u mips=%u lv=%u sl=%u load=%u view=%d fresh=%d init=%u\n",
               glass_dbg_pass, (unsigned long long)m->id, m->w, m->h, m->fmt, target_mips, level, slice,
               m->load, e->is_view, fresh, m->init_len);
    e->rt = 1;
    e->last_use = frame_no;
    if (!e->is_view && level < 32) {
        if (level == 0 && e->mip_levels > 1) e->mip_have_mask = 1u;
        else e->mip_have_mask |= 1u << level;
    }
    if (level == 0 && (fresh || m->load != 1)) {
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
        if (rwa_clear_pass_levels(col, &level, &slice, 1, 1, c4, NULL, NULL, NULL, why, sizeof why))
            printf("pass clear (level %u): %s\n", level, why);
        dirty_since_finish = 1;
    } else if (init && m->init_len >= (size_t)m->pitch * m->h) {
        finish();
        unsigned o3[3] = {0, 0, 0}, s3[3] = {m->w, m->h, 1};
        if (rwa_texture_write(e->t, 0, 0, o3, s3, init, m->pitch, why, sizeof why))
            printf("pass init: %s\n", why);
    }
}

static void on_tex(const struct mg_tex *m, const uint8_t *bytes);

static const uint8_t *iso_plane0(MalumIOSurfaceRef s, size_t *w, size_t *h, size_t *bpr, size_t *alloc) {
    if (!s) return NULL;
    if (IOSurfaceGetPlaneCount(s) > 0) {
        *w = IOSurfaceGetWidthOfPlane(s, 0);
        *h = IOSurfaceGetHeightOfPlane(s, 0);
        *bpr = IOSurfaceGetBytesPerRowOfPlane(s, 0);
        *alloc = IOSurfaceGetAllocSize(s);
        return (const uint8_t *)IOSurfaceGetBaseAddressOfPlane(s, 0);
    }
    *w = IOSurfaceGetWidth(s);
    *h = IOSurfaceGetHeight(s);
    *bpr = IOSurfaceGetBytesPerRow(s);
    *alloc = IOSurfaceGetAllocSize(s);
    return (const uint8_t *)IOSurfaceGetBaseAddress(s);
}

static void on_tex_iso(const struct mg_tex *m) {
    MalumIOSurfaceRef surf = IOSurfaceLookup(m->iosurface_id);
    if (!surf) {
        note("texture", "IOSurfaceLookup failed");
        return;
    }
    size_t w = 0, h = 0, bpr = 0, alloc = 0;
    const uint8_t *base = iso_plane0(surf, &w, &h, &bpr, &alloc);
    if (!base || w != m->w || h != m->h || bpr != m->pitch || (size_t)bpr * h > alloc)
        note("texture", "shared IOSurface dimensions do not match the texture");
    else
        on_tex(m, base);
    CFRelease(surf);
}

static unsigned mip_dbg_n;
static void mip_stats(const char *what, struct tex *e, unsigned level, unsigned w, unsigned h, unsigned pitch,
                      const uint8_t *bytes, size_t len) {
    if (mip_dbg_n++ >= 320) return;
    size_t n = len < (size_t)pitch * h ? len : (size_t)pitch * h;
    size_t nz = 0;
    for (size_t i = 0; i < n; i++)
        if (bytes[i]) nz++;
    unsigned h0 = 0, h1 = 0, h2 = 0, h3 = 0;
    if (n >= 8) {
        uint16_t v[4];
        memcpy(v, bytes, 8);
        h0 = v[0]; h1 = v[1]; h2 = v[2]; h3 = v[3];
    }
    printf("%s id=%llu %ux%u/f%u mips=%u lv=%u w=%u h=%u pitch=%u len=%zu nz=%zu/%zu px=%04x,%04x,%04x,%04x "
           "have=0x%x\n",
           what, (unsigned long long)e->id, e->w, e->h, e->fmt, e->mip_levels, level, w, h, pitch, len, nz, n,
           h0, h1, h2, h3, e->mip_have_mask);
}

static void on_tex(const struct mg_tex *m, const uint8_t *bytes) {
    char why[600] = "";
    unsigned sw = m->sw == 0x05040302u ? 0 : m->sw;
    unsigned mips = m->mip_levels ? m->mip_levels : 1;
    struct tex *e = tex_find(m->id);
    if (e && (e->w != m->w || e->h != m->h || e->fmt != m->fmt || e->rt || e->is_view ||
              e->mip_levels != mips ||
              (m->usage && (m->usage & 0x3fu) != e->usage_metal))) {
        tex_drop(e);
        e = NULL;
    }
    if (e) finish(); /* queued draws must not see the new contents */
    if (!e) {
        evict();
        e = tex_make(m->id, m->w, m->h, m->fmt, mips, 0, 0, m->usage, why, sizeof why);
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
    e->mip_have_mask = 1u; /* the base level is now defined; the plug-in resends every mip after MG_TEX */
    if (mips > 1) mip_stats("texmip", e, 0, m->w, m->h, m->pitch, bytes, m->len);
}

static void on_tex_level(const struct mg_tex_level *m, const uint8_t *bytes, size_t have) {
    char why[600] = "";
    struct tex *e = tex_find(m->id);
    if (e && e->is_view) e = tex_find(e->parent_id);
    if (!e) {
        note("texture level", "texture was not announced before its mip level");
        return;
    }
    if (!e->mip_levels || m->level == 0 || m->level >= e->mip_levels) {
        note("texture level", "mip level is outside the texture's chain");
        return;
    }
    if (!m->w || !m->h || m->pitch < m->w || (size_t)m->pitch * m->h > have || m->len > have) {
        note("texture level", "malformed mip level payload");
        return;
    }
    finish();
    unsigned o3[3] = {0, 0, 0}, s3[3] = {m->w, m->h, 1};
    if (rwa_texture_write(e->t, m->level, 0, o3, s3, bytes, m->pitch, why, sizeof why)) {
        note("texture level", why);
        return;
    }
    e->mip_have_mask |= 1u << m->level;
    mip_stats("texmip", e, m->level, m->w, m->h, m->pitch, bytes, m->len);
}

static float mip_h2f(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t e = (h >> 10) & 31u, m = h & 1023u;
    uint32_t u;
    if (e == 0) {
        if (!m) u = sign;
        else {
            int ex = 113;
            while (!(m & 0x400u)) { m <<= 1; ex--; }
            m &= 0x3ffu;
            u = sign | ((uint32_t)ex << 23) | (m << 13);
        }
    } else if (e == 31) {
        u = sign | 0x7f800000u | (m << 13);
    } else {
        u = sign | ((e + 112u) << 23) | (m << 13);
    }
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static uint16_t mip_f2h(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    uint16_t sign = (uint16_t)((u >> 16) & 0x8000u);
    int e = (int)((u >> 23) & 0xffu) - 127 + 15;
    uint32_t m = u & 0x7fffffu;
    if (((u >> 23) & 0xffu) == 0xffu) return (uint16_t)(sign | 0x7c00u | (m ? 0x200u : 0u));
    if (e <= 0) {
        if (e < -10) return sign;
        m |= 0x800000u;
        return (uint16_t)(sign | (m >> (14 - e)));
    }
    if (e >= 31) return (uint16_t)(sign | 0x7c00u);
    uint32_t h = ((uint32_t)e << 10) | (m >> 13);
    if (m & 0x1000u) h++;
    return (uint16_t)(sign | h);
}

static int tex_ensure_mips(struct tex *e) {
    char why[400] = "";
    if (!e || e->is_view || e->mip_levels <= 1) return 0;
    unsigned full = e->mip_levels >= 32 ? 0xffffffffu : ((1u << e->mip_levels) - 1u);
    if ((e->mip_have_mask & full) == full) return 0;
    if (e->fmt != 115u && e->fmt != 80u && e->fmt != 81u) {
        note("mipgen", "unsupported pixel format");
        return -1;
    }
    unsigned bpp = e->bpp;
    size_t cap = (size_t)e->w * e->h * bpp;
    uint8_t *cur = (uint8_t *)malloc(cap ? cap : 1), *nxt = (uint8_t *)malloc(cap ? cap : 1);
    if (!cur || !nxt) {
        free(cur); free(nxt);
        note("mipgen", "out of memory");
        return -1;
    }
    finish();
    unsigned o3[3] = {0, 0, 0}, s3[3] = {e->w, e->h, 1};
    size_t stride = (size_t)e->w * bpp;
    if (rwa_texture_read(e->t, 0, 0, o3, s3, cur, stride, why, sizeof why)) {
        note("mipgen", why);
        free(cur); free(nxt);
        return -1;
    }
    /* Level 0 is defined on the daemon if a pass rendered it before any upload. */
    e->mip_have_mask |= 1u;
    unsigned lw = e->w, lh = e->h;
    unsigned made = 0;
    for (unsigned lv = 1; lv < e->mip_levels; lv++) {
        unsigned nw = lw / 2; if (!nw) nw = 1;
        unsigned nh = lh / 2; if (!nh) nh = 1;
        if ((e->mip_have_mask & (1u << lv)) == 0) {
            for (unsigned y = 0; y < nh; y++) {
                unsigned sy0 = y * 2, sy1 = sy0 + 1 < lh ? sy0 + 1 : lh - 1;
                if (sy0 >= lh) sy0 = lh - 1;
                for (unsigned x = 0; x < nw; x++) {
                    unsigned sx0 = x * 2, sx1 = sx0 + 1 < lw ? sx0 + 1 : lw - 1;
                    if (sx0 >= lw) sx0 = lw - 1;
                    const uint8_t *p00 = cur + ((size_t)sy0 * lw + sx0) * bpp;
                    const uint8_t *p01 = cur + ((size_t)sy0 * lw + sx1) * bpp;
                    const uint8_t *p10 = cur + ((size_t)sy1 * lw + sx0) * bpp;
                    const uint8_t *p11 = cur + ((size_t)sy1 * lw + sx1) * bpp;
                    uint8_t *d = nxt + ((size_t)y * nw + x) * bpp;
                    if (e->fmt == 115u && bpp == 8) {
                        uint16_t h[4];
                        memcpy(h, p00, 8);
                        for (unsigned c = 0; c < 4; c++) {
                            float a = mip_h2f(h[c]);
                            uint16_t v;
                            memcpy(&v, p01 + c * 2, 2); a += mip_h2f(v);
                            memcpy(&v, p10 + c * 2, 2); a += mip_h2f(v);
                            memcpy(&v, p11 + c * 2, 2); a += mip_h2f(v);
                            h[c] = mip_f2h(a * 0.25f);
                        }
                        memcpy(d, h, 8);
                    } else {
                        for (unsigned c = 0; c < bpp; c++) {
                            unsigned a = p00[c] + p01[c] + p10[c] + p11[c];
                            d[c] = (uint8_t)((a + 2u) >> 2);
                        }
                    }
                }
            }
            unsigned o[3] = {0, 0, 0}, s[3] = {nw, nh, 1};
            if (rwa_texture_write(e->t, lv, 0, o, s, nxt, (size_t)nw * bpp, why, sizeof why)) {
                note("mipgen", why);
                break;
            }
            e->mip_have_mask |= 1u << lv;
            made++;
            uint8_t *tmp = cur; cur = nxt; nxt = tmp;
            lw = nw; lh = nh;
        } else {
            unsigned o[3] = {0, 0, 0}, s[3] = {nw, nh, 1};
            if (rwa_texture_read(e->t, lv, 0, o, s, nxt, (size_t)nw * bpp, why, sizeof why)) break;
            uint8_t *tmp = cur; cur = nxt; nxt = tmp;
            lw = nw; lh = nh;
        }
    }
    printf("mipgen id=%llu %ux%u/f%u mips=%u made=%u have=0x%x\n", (unsigned long long)e->id, e->w, e->h,
           e->fmt, e->mip_levels, made, e->mip_have_mask);
    free(cur); free(nxt);
    return 0;
}

static unsigned texcopy_dbg_n;
static void on_tex_copy(const struct mg_tex_copy *m) {
    char why[400] = "";
    struct tex *src = tex_find(m->src_id), *dst = tex_find(m->dst_id);
    if (!src || !dst) {
        note("texcopy", "source or destination texture is not known");
        return;
    }
    struct tex *dstroot = dst->is_view ? tex_find(dst->parent_id) : dst;
    if (!dstroot) {
        note("texcopy", "destination view parent is missing");
        return;
    }
    if (m->src_level >= src->mip_levels || m->dst_level >= dstroot->mip_levels) {
        note("texcopy", "copy level is outside a texture's mip chain");
        return;
    }
    unsigned sw = src->w >> m->src_level, sh = src->h >> m->src_level;
    unsigned dw = dstroot->w >> m->dst_level, dh = dstroot->h >> m->dst_level;
    if (!sw) sw = 1;
    if (!sh) sh = 1;
    if (!dw) dw = 1;
    if (!dh) dh = 1;
    if (!m->w || !m->h || m->src_x + m->w > sw || m->src_y + m->h > sh ||
        m->dst_x + m->w > dw || m->dst_y + m->h > dh) {
        note("texcopy", "copy rectangle is outside the source or destination level");
        return;
    }
    finish();
    unsigned so[3] = {m->src_x, m->src_y, 0}, ss[3] = {m->w, m->h, 1};
    unsigned do_[3] = {m->dst_x, m->dst_y, 0};
    struct rwa_texture *dst_t = dst->t;
    if (rwa_texture_copy(src->t, 0, m->src_level, so, ss, dst_t, 0, m->dst_level, do_, why,
                         sizeof why)) {
        note("texcopy", why);
        return;
    }
    if (m->dst_level < 32) {
        if (m->dst_level == 0 && dstroot->mip_levels > 1)
            dstroot->mip_have_mask = 1u;
        else
            dstroot->mip_have_mask |= 1u << m->dst_level;
    }
    dirty_since_finish = 1;
    if (texcopy_dbg_n++ < 120)
        printf("texcopy %llu lv%u -> %llu lv%u %ux%u (%u,%u)->(%u,%u)\n",
               (unsigned long long)m->src_id, m->src_level, (unsigned long long)m->dst_id,
               m->dst_level, m->w, m->h, m->src_x, m->src_y, m->dst_x, m->dst_y);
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
    if (m->first_level || m->first_slice || m->slice_count > 1 ||
        (m->level_count && m->level_count != parent->mip_levels)) {
        static unsigned said_views;
        if (said_views++ < 8)
            printf("texture view %llu of %llu truncates levels %u+%u -> %u and slices %u+%u\n",
                   (unsigned long long)m->id, (unsigned long long)m->parent_id, m->first_level,
                   m->level_count, parent->mip_levels, m->first_slice, m->slice_count);
    }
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
    e->usage = parent->usage;
    e->usage_metal = parent->usage_metal;
    e->mip_levels = parent->mip_levels;
    e->mip_have_mask = parent->mip_have_mask;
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

static void prewarm_all_pipelines(void);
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
                prewarm_all_pipelines();
                pthread_mutex_lock(&warm_lock);
                warm_complete = 1;
                pthread_cond_broadcast(&warm_cond);
                pthread_mutex_unlock(&warm_lock);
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

static struct rwa_texture *dummy_tex(unsigned type, unsigned element, int is32);
static struct rwa_sampler *dflt_sampler(void);

/* Compile the QPU shader variants for every manifest pipeline now, while no client is connected:
 * Gallium defers V3D fragment compilation until a draw uses the pipeline, and those first-use
 * compiles took 250-900 ms each (and kept the daemon at 100% CPU) while WindowServer was waiting.
 * The tiny draws use the same dummy buffers/textures as the plug-in's fallback slots; Mesa's disk
 * cache keeps later boots from paying the compile cost again. */
static void prewarm_all_pipelines(void) {
    char why[600] = "";
    struct rwa_buffer *db = rwa_buffer_create(dev, 131072, why, sizeof why);
    if (db) memset(rwa_buffer_map(db), 0, 131072);
    struct rwa_buffer *vb0 = rwa_buffer_create(dev, 4096, why, sizeof why);
    if (vb0) {
        uint32_t *w = (uint32_t *)rwa_buffer_map(vb0);
        memset(w, 0, 4096);
        w[0] = 0x3f800000u;
    }
    struct rwa_sampler *smp = dflt_sampler();
    unsigned rfmts[16];
    struct rwa_texture *rts[16];
    unsigned nrt = 0, okc = 0, failed = 0;
    const double t0 = now_ms();
    for (unsigned idx = 0; idx < nrcache; ++idx) {
        struct rcache *rc = &rcaches[idx];
        if (!rc->r || rc->state != PIPE_READY) continue;
        const struct pipe_ent *pe = rc->pipeline;
        const unsigned fmt = rc->fmt;
        struct rwa_texture *rt = NULL;
        for (unsigned j = 0; j < nrt; j++)
            if (rfmts[j] == fmt) {
                rt = rts[j];
                break;
            }
        if (!rt && nrt < 16) {
            struct rwa_texture_shape sh = {.pixel_format = fmt,
                                           .type = 2,
                                           .width = 4,
                                           .height = 4,
                                           .depth = 1,
                                           .array_length = 1,
                                           .mip_levels = 1,
                                           .sample_count = 1,
                                           .usage = 1 | 4};
            rt = rwa_texture_create(dev, &sh, why, sizeof why);
            if (rt) {
                rfmts[nrt] = fmt;
                rts[nrt++] = rt;
            }
        }
        if (!rt || !db || !vb0 || !smp) continue;
        unsigned nvb = rc->info.vertex_buffers > 16 ? 16 : rc->info.vertex_buffers;
        if (nvb == 0) nvb = 1;
        unsigned nfb = rc->info.fragment_buffers > 16 ? 16 : rc->info.fragment_buffers;
        struct rwa_buffer *vbufs[16] = {0}, *fbufs[16] = {0};
        struct rwa_buffer_bind vtab[16], ftab[16];
        struct rwa_vertex_stream streams[16];
        memset(vtab, 0, sizeof vtab);
        memset(ftab, 0, sizeof ftab);
        memset(streams, 0, sizeof streams);
        int is_stream[16] = {0};
        unsigned nstreams = 0;
        for (unsigned k = 0; k < RWA_MAX_VERTEX_ATTRIBUTES; k++) {
            const unsigned bi = pe->shape.vertex_attribute[k].buffer_index;
            if (pe->shape.vertex_attribute[k].format && bi < 16) {
                is_stream[bi] = 1;
                if (bi + 1 > nstreams) nstreams = bi + 1;
            }
        }
        for (unsigned i = 0; i < 16; i++) {
            if (is_stream[i]) {
                streams[i].buffer = i == 0 ? vb0 : db;
                streams[i].offset = 0;
            } else if (i < nvb) {
                vbufs[i] = i == 0 ? vb0 : db;
                vtab[i].buffer = vbufs[i];
            }
        }
        for (unsigned i = 0; i < nfb; i++) {
            fbufs[i] = db;
            ftab[i].buffer = db;
        }
        struct rwa_sampler *fsmp[16] = {0};
        unsigned ns = rc->info.fragment_samplers > 16 ? 16 : rc->info.fragment_samplers;
        for (unsigned i = 0; i < ns; i++)
            fsmp[i] = smp;
        struct rwa_texture *const col[1] = {rt};
        unsigned masks[8];
        unsigned nmasks = 0;
        for (unsigned k = 0; k < pe->ntm && k < 8; k++)
            masks[nmasks++] = pe->tmasks[k];
        if (!nmasks) masks[nmasks++] = 0;
        for (unsigned mi = 0; mi < nmasks; mi++) {
            /* V3D bakes the fragment stage's reduced primitive kind (point/line/triangle)
             * into its shader key; WindowServer uses the same CoreAnimation pipelines for
             * both triangle quads and line/point decorations (e.g. the Xghfc glass and
             * TcmaLln layers), so compile every class rather than only triangles. */
            static const unsigned prewarm_prims[] = {3, 1, 0};
            for (unsigned pi = 0; pi < sizeof(prewarm_prims) / sizeof(prewarm_prims[0]); pi++) {
            struct rwa_texture *ftex[32] = {0};
            unsigned nft = 0;
            for (unsigned j = 0; j < rc->ntd; j++) {
                unsigned ix = rc->td[j].index;
                unsigned ty = rc->td[j].type_known ? rc->td[j].type : 2;
                if (ix >= 32 || (ty != 2 && ty != 7)) continue;
                ftex[ix] = dummy_tex(ty, rc->td[j].element, (masks[mi] >> ix) & 1u);
                if (ftex[ix] && ix + 1 > nft) nft = ix + 1;
            }
            struct rwa_draw d;
            memset(&d, 0, sizeof d);
            d.color = col;
            d.color_count = 1;
            d.primitive = prewarm_prims[pi];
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
            d.vertex_streams = streams;
            d.vertex_stream_count = nstreams;
            d.fragment_buffer_table = ftab;
            d.fragment_buffer_table_count = nfb;
            if (rwa_render_draw(rc->r, &d, why, sizeof why)) {
                if (failed++ < 8)
                    printf("prewarm %s fmt %u prim=%u mask=0x%x: %s\n", pe->label, fmt,
                           prewarm_prims[pi], masks[mi], why);
            } else {
                okc++;
            }
            }
        }
    }
    if (rwa_finish(dev, why, sizeof why)) printf("prewarm finish: %s\n", why);
    for (unsigned i = 0; i < nrt; i++)
        rwa_texture_destroy(rts[i]);
    if (vb0) rwa_buffer_destroy(vb0);
    if (db) rwa_buffer_destroy(db);
    printf("prewarmed %u pipelines in %.0f ms (%u failed)\n", okc, now_ms() - t0, failed);
    for (unsigned k = 0; k < 2; k++)
        xghfc_qpu_ready(k);
}

static struct rwa_texture *dummy_tex(unsigned type, unsigned element, int is32) {
    static struct rwa_texture *cache[2][3][2];
    unsigned ti = type == 7 ? 1 : 0, ei = element == RWA_ELEMENT_INT    ? 1
                                          : element == RWA_ELEMENT_UINT ? 2
                                                                        : 0;
    if (type != 2 && type != 7) return NULL;
    if (cache[ti][ei][is32]) return cache[ti][ei][is32];
    char why[400] = "";
    /* 16-bit-return formats (..., RGBA8Unorm) versus 32-bit-return ones (RGBA32Sint/Uint,
     * RGBA16Unorm): V3D bakes each sampler's return width into the fragment QPU shader key. */
    unsigned fmt = !is32 ? (ei == 1 ? 74 : ei == 2 ? 73 : 70)
                         : (ei == 1 ? 124 : ei == 2 ? 123 : 110);
    unsigned n = ti ? 2 : 1;
    unsigned bpp = !is32 ? 4 : ei ? 16 : 8;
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
        printf("dummy texture type %u fmt %u: %s\n", type, fmt, why);
        return NULL;
    }
    uint8_t px[2 * 2 * 2 * 16];
    memset(px, 0, sizeof px);
    if (ti)
        for (unsigned z = 0; z < 2; z++)
            for (unsigned y = 0; y < 2; y++)
                for (unsigned x = 0; x < 2; x++) {
                    uint8_t *q = px + ((z * 2 + y) * 2 + x) * bpp;
                    if (bpp == 4) {
                        q[0] = x ? 255 : 0;
                        q[1] = y ? 255 : 0;
                        q[2] = z ? 255 : 0;
                        q[3] = 255;
                    }
                }
    unsigned o3[3] = {0, 0, 0}, s3[3] = {n, n, ti ? 2 : 1};
    if (rwa_texture_write(t, 0, 0, o3, s3, px, n * bpp, why, sizeof why))
        printf("dummy texture write: %s\n", why);
    return cache[ti][ei][is32] = t;
}

/* MTLPixelFormat values whose V3D sampler return width is 32 bits (v3dx_format_table.c). */
static int tex_mtl_is_32b(unsigned fmt) {
    switch (fmt) {
    case 20: case 22: case 53: case 54: case 55:
    case 60: case 62: case 103: case 104: case 105:
    case 110: case 112: case 123: case 124: case 125:
    case 250: case 252: case 260:
        return 1;
    default:
        return 0;
    }
}

/* Log each pipeline's observed sampler_is_32b mask once so mk_manifest can record it and prewarm it. */
static struct {
    char label[160];
    unsigned fmt, mask;
} seen_masks[512];
static unsigned nseen_masks;
static void note_texmask(const char *label, unsigned fmt, unsigned mask) {
    for (unsigned i = 0; i < nseen_masks; i++)
        if (seen_masks[i].fmt == fmt && seen_masks[i].mask == mask &&
            !strcmp(seen_masks[i].label, label))
            return;
    if (nseen_masks >= 512) return;
    snprintf(seen_masks[nseen_masks].label, sizeof seen_masks[0].label, "%s", label);
    seen_masks[nseen_masks].fmt = fmt;
    seen_masks[nseen_masks].mask = mask;
    nseen_masks++;
    printf("texmask %s fmt %u mask=0x%x\n", label, fmt, mask);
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
    unsigned need_vb = rc->info.vertex_buffers > 16 ? 16 : rc->info.vertex_buffers;
    unsigned need_fb = rc->info.fragment_buffers > 16 ? 16 : rc->info.fragment_buffers;
    size_t total = 0, dummy_need = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (m->vb_len[i]) total += align256(m->vb_len[i]);
        if (m->fb_len[i]) total += align256(m->fb_len[i]);
    }
    if (m->indexed && m->ib_len) total += align256(m->ib_len);
    for (unsigned i = 0; i < need_vb; i++)
        if (!is_stream[i] && !m->vb_len[i]) {
            size_t d = (i == 7) ? 131072u : (i == 8 ? 65536u : 4096u);
            if (d > dummy_need) dummy_need = d;
        }
    for (unsigned i = 0; i < need_fb; i++)
        if (!m->fb_len[i]) {
            size_t d = (i == 7) ? 131072u : (i == 8 ? 65536u : 4096u);
            if (d > dummy_need) dummy_need = d;
        }
    total += dummy_need;
    if (!total) total = 4096u;
    uint8_t *map = NULL;
    struct rwa_buffer *db = draw_buffer_begin(total, &map, why, sizeof why);
    if (!db) {
        n_refused++;
        note(m->label, why[0] ? why : "upload arena exhausted");
        return;
    }
    size_t off = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (!m->vb_len[i]) continue;
        size_t al = align256(m->vb_len[i]);
        memcpy(map + off, p, m->vb_len[i]);
        size_t boff = off;
        off += al;
        p += m->vb_len[i];
        if (is_stream[i]) {
            streams[i].buffer = db;
            streams[i].offset = boff;
        } else {
            vbufs[i] = db;
            vtab[i].buffer = db;
            vtab[i].offset = boff;
            nvb = i + 1;
        }
    }
    for (unsigned i = 0; i < 16; i++) {
        if (!m->fb_len[i]) continue;
        size_t al = align256(m->fb_len[i]);
        memcpy(map + off, p, m->fb_len[i]);
        fbufs[i] = db;
        ftab[i].buffer = db;
        ftab[i].offset = off;
        off += al;
        p += m->fb_len[i];
        nfb = i + 1;
    }
    struct rwa_buffer *ib = NULL;
    size_t ibo = 0;
    if (m->indexed) {
        if (!m->ib_len) {
            n_refused++;
            note(m->label, "index data missing");
            return;
        }
        memcpy(map + off, p, m->ib_len);
        ib = db;
        ibo = off;
        off += align256(m->ib_len);
        p += m->ib_len;
    }
    size_t dummy_off = off;
    if (dummy_need) memset(map + dummy_off, 0, dummy_need);
    for (unsigned i = 0; i < need_vb; i++) {
        if (!is_stream[i] && !vbufs[i]) {
            vbufs[i] = db;
            vtab[i].buffer = db;
            vtab[i].offset = dummy_off;
            if (i + 1 > nvb) nvb = i + 1;
        }
    }
    for (unsigned i = 0; i < need_fb; i++) {
        if (!fbufs[i]) {
            fbufs[i] = db;
            ftab[i].buffer = db;
            ftab[i].offset = dummy_off;
            if (i + 1 > nfb) nfb = i + 1;
        }
    }
    struct rwa_texture *ftex[32] = {0};
    unsigned nft = 0, texmask = 0;
    for (unsigned i = 0; i < 32; i++) {
        if (!m->ft_kind[i]) continue;
        struct tex *t = tex_find(m->ft_id[i]);
        if (t) {
            ftex[i] = t->t;
            nft = i + 1;
            if (tex_mtl_is_32b(t->fmt)) texmask |= 1u << i;
            t->last_use = frame_no;
            struct tex *root = t;
            if (t->is_view) {
                struct tex *par = tex_find(t->parent_id);
                if (par) { par->last_use = frame_no; root = par; }
            }
            if (root->mip_levels > 1) tex_ensure_mips(root);
        }
    }
    for (unsigned k = 0; k < rc->ntd; k++) {
        unsigned ix = rc->td[k].index;
        if (ix >= 32) continue;
        unsigned ty = rc->td[k].type_known ? rc->td[k].type : 2;
        if (ftex[ix] && ty == 2) continue;
        struct rwa_texture *dt = dummy_tex(ty, rc->td[k].element, 0);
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
    unsigned rt_level = m->rt_level, rt_slice = m->rt_slice;
    struct rwa_draw d;
    memset(&d, 0, sizeof d);
    d.color = col;
    d.color_count = 1;
    d.color_level = &rt_level;
    d.color_layer = &rt_slice;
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
    if (!rt->is_view && rt_level == 0 && rt->mip_levels > 1) rt->mip_have_mask = 1u;
    note_texmask(m->label, rt->fmt, texmask);
    static unsigned xghfc_dbg_n;
    if (glass_dbg_on && strstr(m->label, "Xghfc") && xghfc_dbg_n < 80) {
        if (xghfc_dbg_n < 6) {
            unsigned which[3] = {0, 1, 8};
            printf("xghfcbuf#%u rt=%llux%u", xghfc_dbg_n, (unsigned long long)m->rt_id, rt->h);
            for (unsigned wi = 0; wi < 3; wi++) {
                unsigned ix = which[wi];
                if (m->fb_len[ix] && ftab[ix].buffer == db && ftab[ix].offset < total) {
                    const uint8_t *q = map + ftab[ix].offset;
                    unsigned n = m->fb_len[ix] < 64 ? m->fb_len[ix] : 64;
                    printf(" fb%u=", ix);
                    for (unsigned k = 0; k < n; k++) printf("%02x", q[k]);
                }
            }
            printf("\n");
        }
        printf("xghfcdraw %s rt=%llux%u cnt=%u idx=%u", m->label, (unsigned long long)m->rt_id,
               rt->h, m->count, m->indexed);
        for (unsigned k = 0; k < 16; k++)
            if (m->vb_len[k]) printf(" vb%u=%u", k, m->vb_len[k]);
        for (unsigned k = 0; k < 16; k++)
            if (m->fb_len[k]) printf(" fb%u=%u", k, m->fb_len[k]);
        for (unsigned k = 0; k < 32; k++)
            if (m->ft_kind[k]) printf(" ft%u=%llu:k%u", k, (unsigned long long)m->ft_id[k], m->ft_kind[k]);
        printf("\n");
        xghfc_dbg_n++;
    }
    if (glass_dbg_on && glass_dbg_draw++ < 2000) {
        char ftb[900];
        size_t fo = 0;
        ftb[0] = 0;
        for (unsigned i = 0; i < 32 && fo + 80 < sizeof ftb; i++) {
            if (!m->ft_kind[i]) continue;
            struct tex *tx = tex_find(m->ft_id[i]);
            if (tx)
                fo += (size_t)snprintf(ftb + fo, sizeof ftb - fo, " ft%u=%c%llu:%ux%u/f%u/sw%x/m%u/h%x%s", i,
                                       tx->is_view ? 'V' : (tx->rt ? 'R' : 'T'),
                                       (unsigned long long)m->ft_id[i], tx->w, tx->h, tx->fmt, tx->sw,
                                       tx->mip_levels, tx->mip_have_mask, tx->is_view ? "(view)" : "");
            else
                fo += (size_t)snprintf(ftb + fo, sizeof ftb - fo, " ft%u=MISS(%llu)", i,
                                       (unsigned long long)m->ft_id[i]);
        }
        for (unsigned k = 0; k < rc->ntd && fo + 24 < sizeof ftb; k++) {
            unsigned ix = rc->td[k].index;
            if (ix < 32 && !m->ft_kind[ix])
                fo += (size_t)snprintf(ftb + fo, sizeof ftb - fo, " dummy%u(type%u)", ix,
                                       rc->td[k].type_known ? rc->td[k].type : 2u);
        }
        printf("gdraw#%u %s rt=%llu %ux%u/f%u/m%u/lv%u prim=%u start=%u cnt=%u idx=%u isz=%u inst=%u "
               "vp=%d(%.0f,%.0f,%.0f,%.0f) sc=%d(%u,%u,%u,%u) fb=%u,%u,%u,%u vb=%u,%u,%u%s\n",
               glass_dbg_draw, m->label, (unsigned long long)m->rt_id, rt->w, rt->h, rt->fmt,
               rt->mip_levels, rt_level, m->prim, m->start, m->count, m->indexed, m->itype,
               m->inst ? m->inst : 1, m->has_vp, m->vp[0], m->vp[1], m->vp[2], m->vp[3], m->has_sc,
               m->sc[0], m->sc[1], m->sc[2], m->sc[3], m->fb_len[0], m->fb_len[1], m->fb_len[6],
               m->fb_len[9], m->vb_len[0], m->vb_len[1], m->vb_len[2], ftb);
    }
    {
        static unsigned dbg_draw_n;
        int glassy = (strstr(m->label, "Tgbg") || strstr(m->label, "Tgbh") || strstr(m->label, "Tgsh") ||
                      strstr(m->label, "Tds") || strstr(m->label, "Tsb3") || strstr(m->label, "Tvrb") ||
                      strstr(m->label, "Tvcm") || strstr(m->label, "Trim") || strstr(m->label, "Tpnc") ||
                      strstr(m->label, "Badc") || strstr(m->label, "TimgXhfcu") || strstr(m->label, "Tdkf") ||
                      strstr(m->label, "Tcr") || strstr(m->label, "TimgXhfc"));
        if (glassy && dbg_draw_n++ < 400) {
            struct tex *t3 = m->ft_kind[3] ? tex_find(m->ft_id[3]) : NULL;
            struct tex *t4 = m->ft_kind[4] ? tex_find(m->ft_id[4]) : NULL;
            printf("dbgdraw %s rt=%ux%u fmt=%u mips=%u lv=%u vp=%d(%g,%g,%g,%g) sc=%d(%u,%u,%u,%u) "
                   "t3=%s t4=%s fblen=%u,%u,%u,%u\n",
                   m->label, rt->w, rt->h, rt->fmt, rt->mip_levels, rt_level, m->has_vp, m->vp[0],
                   m->vp[1], m->vp[2], m->vp[3], m->has_sc, m->sc[0], m->sc[1], m->sc[2], m->sc[3],
                   t3 ? "yes" : "no", t4 ? "yes" : "no", m->fb_len[1], m->fb_len[6], m->fb_len[9],
                   m->fb_len[0]);
        }
    }
    td = now_ms() - td;
    frame_draw_ms += td;
    if (td > 200) printf("slow draw %s fmt %u: %.0f ms\n", m->label, rt->fmt, td);
    dirty_since_finish = 1;
    n_ok++;
    if (rt_level == 0) {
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
    if (!glass_dbg_on) {
        int fd = open("/private/var/db/malum/glassdbg", 0);
        if (fd >= 0) {
            close(fd);
            glass_dbg_on = 1;
            printf("GLASSDBG enabled at frame %llu\n", (unsigned long long)frame_no);
        }
    }
    memset(rep, 0, sizeof *rep);
    const double tp0 = now_ms();
    finish();
    pool_reset();
    const double tp1 = now_ms();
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
            frame_draw_ms = 0;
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
    unsigned o3[3] = {x, y, 0}, s3[3] = {w, h, 1};
    const double tp2 = now_ms();
    int direct_done = 0;
    if ((client_caps & MG_CAP_ISO_SHARE) && m->iosurface_id) {
        MalumIOSurfaceRef surf = IOSurfaceLookup(m->iosurface_id);
        if (surf) {
            size_t sw = 0, sh = 0, sbpr = 0, salloc = 0;
            const uint8_t *base = iso_plane0(surf, &sw, &sh, &sbpr, &salloc);
            if (base && sw == e->w && sh == e->h && (size_t)(x + w) * e->bpp <= sbpr &&
                (size_t)(y + h) * sbpr <= salloc) {
                uint8_t *dst = (uint8_t *)base + (size_t)y * sbpr + (size_t)x * e->bpp;
                if (!rwa_texture_read(e->t, 0, 0, o3, s3, dst, sbpr, why, sizeof why))
                    direct_done = 1;
                else
                    printf("present direct read: %s\n", why);
            } else {
                note("present", "shared IOSurface dimensions do not match the target");
            }
            CFRelease(surf);
        } else {
            note("present", "IOSurfaceLookup failed");
        }
    }
    double tp3, tp4;
    if (!direct_done) {
        if ((size_t)(x + w) * e->bpp > MG_FB_STRIDE || y + h > MG_FB_ROWS) {
            rep->status = 4;
            return;
        }
        /* Read the changed rectangle straight into the shared framebuffer mapping at its target
         * position and the target's row stride: no scratch buffer and no second full-frame copy. */
        uint8_t *dst = fb_map + (size_t)y * MG_FB_STRIDE + (size_t)x * e->bpp;
        if (rwa_texture_read(e->t, 0, 0, o3, s3, dst, MG_FB_STRIDE, why, sizeof why)) {
            printf("present read: %s\n", why);
            rep->status = 6;
            return;
        }
        tp3 = now_ms();
        tp4 = tp3;
    } else {
        tp3 = now_ms();
        tp4 = tp3;
        rep->direct = 1;
    }
    if (tp4 - tp0 > 100.0)
        printf("slow present #%llu: %.0f ms (finish %.0f, read %.0f, copy %.0f%s) %ux%u\n",
               (unsigned long long)(frame_no + 1u), tp4 - tp0, tp1 - tp0, tp3 - tp2, tp4 - tp3,
               direct_done ? ", direct" : "", w, h);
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
    draw_ms_acc += frame_draw_ms;
    frame_draw_ms = 0;
    finish_ms_acc += tp1 - tp0;
    read_ms_acc += tp3 - tp2;
    present_ms_acc += tp4 - tp0;
    timed_frames++;
    if (timed_frames >= 30) {
        printf("avg30 draw %.1f ms finish %.1f read %.1f present %.1f\n",
               draw_ms_acc / timed_frames, finish_ms_acc / timed_frames,
               read_ms_acc / timed_frames, present_ms_acc / timed_frames);
        draw_ms_acc = finish_ms_acc = read_ms_acc = present_ms_acc = 0;
        timed_frames = 0;
    }
    evict();
}

/* ---- compute dispatches ------------------------------------------------------------------------------------------- */
struct compute_cache {
    const struct spec *sp;
    struct rwa_compute *c;
    struct rwa_compute_info info;
    struct rwa_texture_decl td[16];
    unsigned ntd;
    char why[600];
};
static struct compute_cache ccache[128];
static unsigned nccache;
static unsigned n_compute_ok;
static struct rwa_buffer *compute_dummy;

static struct rwa_buffer *compute_dummy_buffer(void) {
    if (!compute_dummy) {
        char why[300] = "";
        compute_dummy = rwa_buffer_create(dev, 1u << 20, why, sizeof why);
        if (compute_dummy) memset(rwa_buffer_map(compute_dummy), 0, 1u << 20);
        else printf("compute dummy buffer: %s\n", why);
    }
    return compute_dummy;
}

static struct compute_cache *compute_for(const struct spec *sp) {
    for (unsigned i = 0; i < nccache; i++)
        if (ccache[i].sp == sp) return &ccache[i];
    if (nccache >= sizeof ccache / sizeof *ccache) return NULL;
    struct compute_cache *cc = &ccache[nccache++];
    memset(cc, 0, sizeof *cc);
    cc->sp = sp;
    if (!sp->bc || !sp->bcsize) {
        snprintf(cc->why, sizeof cc->why, "no bitcode for %s in the manifest", sp->name);
        return cc;
    }
    double t0 = now_ms();
    cc->c = rwa_compute_create(dev, sp->bc, sp->bcsize, sp->base, &cc->info, cc->why, sizeof cc->why);
    if (cc->c) {
        char w2[400] = "";
        if (rwa_module_textures(dev, sp->bc, sp->bcsize, sp->base, cc->td, 16, &cc->ntd, w2, sizeof w2)) {
            printf("compute textures of %s: %s\n", sp->name, w2);
            cc->ntd = 0;
        }
        double dt = now_ms() - t0;
        if (dt > 500)
            printf("compute pipeline %s (%s): %.0f ms\n", sp->name, sp->base, dt);
    } else {
        printf("compute pipeline %s (%s): %s\n", sp->name, sp->base, cc->why);
    }
    return cc;
}

static void on_compute(const struct mg_compute *m, const uint8_t *data) {
    char why[600] = "";
    const char *label = m->label;
    struct spec *sp = find_spec(label);
    if (!sp || !sp->bc) {
        for (unsigned i = 0; i < nspecs; i++)
            if (!strcmp(specs[i].base, label) && specs[i].bc) {
                sp = &specs[i];
                break;
            }
    }
    if (!sp) {
        note(label, "no compute spec in the manifest");
        return;
    }
    struct compute_cache *cc = compute_for(sp);
    if (!cc || !cc->c) {
        note(label, cc ? cc->why : "compute cache full");
        return;
    }
    if (cc->info.buffers > 16 || cc->info.textures > 16 || cc->info.samplers > 16) {
        note(label, "compute shader needs more than 16 bindings of one kind");
        return;
    }
    unsigned nbuf = cc->info.buffers;
    size_t payload = 0;
    for (unsigned i = 0; i < 16; i++) payload += m->buf_len[i];
    size_t need = 0;
    for (unsigned i = 0; i < 16; i++)
        if (m->buf_len[i]) need += align256(m->buf_len[i]);
    if (!need) need = 4096u;
    uint8_t *map = NULL;
    struct rwa_buffer *ab = draw_buffer_begin(need, &map, why, sizeof why);
    if (!ab) {
        note(label, why[0] ? why : "compute upload arena exhausted");
        return;
    }
    struct rwa_buffer *bufs[16] = {0};
    struct rwa_buffer_bind btab[16];
    memset(btab, 0, sizeof btab);
    const uint8_t *p = data;
    size_t off = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (!m->buf_len[i]) continue;
        memcpy(map + off, p, m->buf_len[i]);
        bufs[i] = ab;
        btab[i].buffer = ab;
        btab[i].offset = off;
        p += m->buf_len[i];
        off += align256(m->buf_len[i]);
    }
    (void)payload;
    struct rwa_buffer *dummy = NULL;
    for (unsigned i = 0; i < nbuf; i++) {
        if (!bufs[i]) {
            if (!dummy) dummy = compute_dummy_buffer();
            if (!dummy) {
                note(label, "no dummy compute buffer");
                return;
            }
            bufs[i] = dummy;
            btab[i].buffer = dummy;
            btab[i].offset = 0;
        }
    }
    struct rwa_texture *ttex[32] = {0};
    unsigned ntexb = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (!m->tex_kind[i]) continue;
        struct tex *te = tex_find(m->tex_id[i]);
        if (!te) {
            note(label, "compute texture was not found on the daemon");
            continue;
        }
        ttex[i] = te->t;
        if (i + 1 > ntexb) ntexb = i + 1;
    }
    for (unsigned j = 0; j < cc->ntd; j++) {
        unsigned ix = cc->td[j].index;
        if (ix >= 16) {
            note(label, "compute shader uses a texture slot past 15");
            return;
        }
        if (ttex[ix]) continue;
        if (cc->td[j].usage & 2u) {
            note(label, "compute shader writes an unbound texture");
            return;
        }
        unsigned ty = cc->td[j].type_known ? cc->td[j].type : 2u;
        struct rwa_texture *dt = dummy_tex(ty, cc->td[j].element, 0);
        if (!dt) {
            note(label, "compute shader needs a texture kind the dummy cache cannot stand in for");
            return;
        }
        ttex[ix] = dt;
        if (ix + 1 > ntexb) ntexb = ix + 1;
    }
    struct rwa_sampler *smp[16] = {0};
    struct rwa_sampler *ds = dflt_sampler();
    if (cc->info.samplers && !ds) {
        note(label, "no default sampler for compute dispatch");
        return;
    }
    for (unsigned i = 0; i < cc->info.samplers; i++) smp[i] = ds;
    for (unsigned i = 0; i < 16; i++)
        if (m->tg_len[i]) rwa_threadgroup_memory_at(cc->c, i, m->tg_len[i]);
    struct rwa_bindings b;
    memset(&b, 0, sizeof b);
    b.buffers = bufs;
    b.buffer_count = nbuf;
    b.textures = ttex;
    b.texture_count = ntexb;
    b.samplers = smp;
    b.sampler_count = cc->info.samplers;
    unsigned ibw = m->ib_width ? m->ib_width : m->tg[0];
    unsigned ibh = m->ib_height ? m->ib_height : m->tg[1];
    if (!ibw || !ibh || ibw > 4096 || ibh > 4096) {
        note(label, "compute imageblock dimensions are out of range");
        return;
    }
    rwa_compute_set_imageblock(cc->c, ibw, ibh);
    double t0 = now_ms();
    int rc = rwa_dispatch_buffers(cc->c, &b, btab, nbuf, m->groups, m->tg, why, sizeof why);
    double dt = now_ms() - t0;
    if (rc) {
        note(label, why);
        return;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (!m->tex_kind[i]) continue;
        struct tex *te = tex_find(m->tex_id[i]);
        if (!te) continue;
        if (te->usage & 2u) {
            dirty_full(te);
            dirty_since_finish = 1;
            if (te->is_view) {
                struct tex *par = tex_find(te->parent_id);
                if (par) dirty_full(par);
            }
        }
    }
    if (++n_compute_ok <= 20 || dt > 100.0)
        printf("compute #%u %s %ux%ux%u groups %ux%ux%u threads ib %ux%u: %.1f ms\n", n_compute_ok,
               label, m->groups[0], m->groups[1], m->groups[2], m->tg[0], m->tg[1], m->tg[2], ibw,
               ibh, dt);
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
    glass_dbg_pass = glass_dbg_draw = 0;
    mip_dbg_n = 0;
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
        client_caps &= (MG_CAP_TEX_RELEASE | MG_CAP_TEX_VIEW | MG_CAP_ISO_SHARE | MG_CAP_COMPUTE |
                        MG_CAP_TEX_LEVEL | MG_CAP_TEX_COPY);
        printf("client hello (texture release %s, texture view %s, iosurface share %s, compute %s, "
               "texture level %s, texture copy %s)\n",
               (client_caps & MG_CAP_TEX_RELEASE) ? "enabled" : "disabled",
               (client_caps & MG_CAP_TEX_VIEW) ? "enabled" : "disabled",
               (client_caps & MG_CAP_ISO_SHARE) ? "enabled" : "disabled",
               (client_caps & MG_CAP_COMPUTE) ? "enabled" : "disabled",
               (client_caps & MG_CAP_TEX_LEVEL) ? "enabled" : "disabled",
               (client_caps & MG_CAP_TEX_COPY) ? "enabled" : "disabled");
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
    case MG_TEX_COPY: {
        struct mg_tex_copy mc;
        if (!(client_caps & MG_CAP_TEX_COPY) || h->len != sizeof mc) return -1;
        memcpy(&mc, buf, sizeof mc);
        on_tex_copy(&mc);
        break;
    }
    case MG_TEX_LEVEL: {
        struct mg_tex_level ml;
        if (!(client_caps & MG_CAP_TEX_LEVEL) || h->len < sizeof ml) return -1;
        memcpy(&ml, buf, sizeof ml);
        if (ml.len && h->len - sizeof ml < ml.len) return -1;
        if (ml.pitch && ml.h && (size_t)ml.pitch * ml.h > h->len - sizeof ml) return -1;
        on_tex_level(&ml, buf + sizeof ml, h->len - sizeof ml);
        break;
    }
    case MG_PASS:
        if (h->len >= sizeof(struct mg_pass)) on_pass((struct mg_pass *)buf, buf + sizeof(struct mg_pass));
        break;
    case MG_TEX:
        if (h->len >= sizeof(struct mg_tex)) {
            struct mg_tex *t = (struct mg_tex *)buf;
            if ((client_caps & MG_CAP_ISO_SHARE) && t->iosurface_id && t->len == 0)
                on_tex_iso(t);
            else if (h->len >= sizeof *t + t->len)
                on_tex(t, buf + sizeof *t);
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
    case MG_COMPUTE:
        if (h->len >= sizeof(struct mg_compute)) {
            const struct mg_compute *mc = (const struct mg_compute *)buf;
            if (!memchr(mc->label, 0, sizeof mc->label)) return -1;
            size_t need = sizeof *mc;
            for (unsigned i = 0; i < 16; i++) {
                if (mc->buf_len[i] > h->len - need) return -1;
                need += mc->buf_len[i];
            }
            if (need <= h->len) on_compute(mc, buf + sizeof *mc);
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
    /* Wait once per frame in rwa_finish (on_present), not after every draw: WindowServer issues
     * hundreds of draws per frame and a fence wait after each turned them into hundreds of
     * synchronous kernel submissions. */
    rwa_draw_wait(0);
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
    pthread_mutex_lock(&warm_lock);
    while (!warm_complete)
        pthread_cond_wait(&warm_cond, &warm_lock);
    pthread_mutex_unlock(&warm_lock);
    int keeper = open_listener();
    if (keeper < 0) return 1;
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
