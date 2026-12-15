/*
 * Project Malum -- rwa_smoke: Metal-over-Gallium (HakiOS/DarwinTV air_metal.c, MIT) on the Pi's V3D.
 *
 *   rwa_smoke                         clear a texture, read it back
 *   rwa_smoke LIB.metallib MANIFEST   build every render pipeline WindowServer asked for (see manifest below) and say
 *                                     which ones this stack compiles, with the library's own sentence for each refusal
 *
 * MANIFEST lines (made from the capture plug-in's logs by rwa/mk_manifest.py):
 *   S <specialized name> <base function> [index=hex ...]      one function specialization
 *   P <label> <vertex name> <fragment name> <pixel format> <blend enabled> <op> <srcRGB> <dstRGB> <srcA> <dstA> <mask>
 * SPDX-License-Identifier: MIT
 */
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __APPLE__
#include <mach/arm/thread_status.h>
#endif

#include "air_metal.h"
#include "nir_air.h"
#include "util/ralloc.h"

static void crash(int sig, siginfo_t *si, void *uc) {
    char b[240];
    int n;
#ifdef __APPLE__
    const ucontext_t *u = uc;
    const _STRUCT_ARM_THREAD_STATE64 *r = &u->uc_mcontext->__ss;
    n = snprintf(b, sizeof b, "\nCRASH sig=%d addr=%p pc=%p lr=%p fp=%p\n", sig, si->si_addr,
                 (void *)arm_thread_state64_get_pc(*r), (void *)arm_thread_state64_get_lr(*r),
                 (void *)arm_thread_state64_get_fp(*r));
#else
    (void)uc;
    n = snprintf(b, sizeof b, "\nCRASH sig=%d addr=%p\n", sig, si->si_addr);
#endif
    write(1, b, (size_t)n);
    void *bt[40];
    int k = backtrace(bt, 40);
    backtrace_symbols_fd(bt, k, 1);
    _exit(128 + sig);
}

static int basic(struct rwa_device *dev) {
    char why[512] = "";
    struct rwa_texture_shape sh = {.pixel_format = 80 /* BGRA8Unorm */,
                                   .type = 2,
                                   .width = 64,
                                   .height = 64,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = 1 | 4};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, sizeof why);
    if (!t) {
        printf("texture_create: %s\n", why);
        return 1;
    }
    const float c[1][4] = {{1.0f, 0.5f, 0.0f, 1.0f}};
    struct rwa_texture *const col[1] = {t};
    if (rwa_clear_pass(col, 1, 1, c, NULL, NULL, NULL, why, sizeof why)) {
        printf("clear_pass: %s\n", why);
        return 1;
    }
    if (rwa_finish(dev, why, sizeof why)) {
        printf("finish: %s\n", why);
        return 1;
    }
    unsigned org[3] = {0, 0, 0}, size[3] = {64, 64, 1};
    unsigned char px[64 * 64 * 4];
    if (rwa_texture_read(t, 0, 0, org, size, px, 64 * 4, why, sizeof why)) {
        printf("texture_read: %s\n", why);
        return 1;
    }
    /* BGRA: byte0 = B, byte1 = G, byte2 = R */
    printf("clear readback bgra=%02x%02x%02x%02x (want 0080ffff)\n", px[0], px[1], px[2], px[3]);
    int ok = px[0] < 4 && px[1] > 0x78 && px[1] < 0x88 && px[2] > 0xfb && px[3] > 0xfb;
    printf("%s: rwa clear pass on v3d\n", ok ? "PASS" : "FAIL");
    rwa_texture_destroy(t);
    return !ok;
}

struct spec {
    char name[96], base[64];
    struct rwa_constant c[96];
    unsigned nc;
    void *bc;
    size_t bcsize;
};
static struct spec specs[512];
static unsigned nspecs;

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

/* One real draw: a quad of four vertices in stream 1 (position float4 @0, two float2, a half4 colour @32, stride 48,
 * the layout WindowServer's fixed_vert_* pipelines were captured with) over a blue 64x64 target, then a readback. */
static const char *draw_label;
static void draw_test(struct rwa_device *dev, struct rwa_render *r, const struct rwa_render_info *info) {
    char why[1024] = "";
    struct rwa_texture_shape sh = {.pixel_format = 80,
                                   .type = 2,
                                   .width = 64,
                                   .height = 64,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = 1 | 4};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, sizeof why);
    if (!t) {
        printf("DRAW texture: %s\n", why);
        return;
    }
    const float blue[4] = {0, 0, 1, 1};
    struct rwa_texture *const col[1] = {t};
    if (rwa_clear_pass(col, 1, 1, &blue, NULL, NULL, NULL, why, sizeof why)) {
        printf("DRAW clear: %s\n", why);
        return;
    }

    struct rwa_buffer *vb = rwa_buffer_create(dev, 4 * 48, why, sizeof why);
    if (!vb) {
        printf("DRAW vb: %s\n", why);
        return;
    }
    float *v = rwa_buffer_map(vb);
    const float pos[4][2] = {{-0.5f, -0.5f}, {0.5f, -0.5f}, {-0.5f, 0.5f}, {0.5f, 0.5f}};
    memset(v, 0, 4 * 48);
    for (int i = 0; i < 4; i++) {
        float *e = v + i * 12;
        e[0] = pos[i][0];
        e[1] = pos[i][1];
        e[2] = 0;
        e[3] = 1;
        uint16_t *h = (uint16_t *)(e + 8);
        h[0] = 0x3c00;
        h[1] = 0x3800;
        h[2] = 0;
        h[3] = 0x3c00; /* half4 (1, 0.5, 0, 1) */
    }
    unsigned nb =
        info->vertex_buffers > info->fragment_buffers ? info->vertex_buffers : info->fragment_buffers;
    if (nb < 2) nb = 2;
    if (nb > 16) nb = 16;
    struct rwa_buffer *bufs[16] = {0}, *vbufs[16] = {0};
    for (unsigned i = 0; i < nb; i++) {
        bufs[i] = rwa_buffer_create(dev, 4096, why, sizeof why);
        if (bufs[i]) {
            float *f = rwa_buffer_map(bufs[i]);
            memset(f, 0, 4096);
            for (int k = 0; k < 4; k++)
                f[k * 5 < 16 ? k * 5 : 0] = 1.0f; /* identity-ish in case it is a matrix */
        }
        vbufs[i] = i == 1 ? NULL : bufs[i];
    }
    printf("DRAW info: vertex_buffers=%u fragment_buffers=%u fragment_textures=%u attrs=%u\n",
           info->vertex_buffers, info->fragment_buffers, info->fragment_textures,
           info->vertex_attribute_count);
    /* textures the fragment stage samples: 4x4 premultiplied (0, 0.5, 0, 0.5) as BGRA8, linear clamped samplers */
    struct rwa_texture *ftex[16] = {0};
    struct rwa_sampler *fsmp[16] = {0};
    unsigned nt = info->fragment_textures > 16 ? 16 : info->fragment_textures,
             ns = info->fragment_samplers > 16 ? 16 : info->fragment_samplers;
    for (unsigned i = 0; i < nt; i++) {
        struct rwa_texture_shape ts = {.pixel_format = 80,
                                       .type = 2,
                                       .width = 4,
                                       .height = 4,
                                       .depth = 1,
                                       .array_length = 1,
                                       .mip_levels = 1,
                                       .sample_count = 1,
                                       .usage = 1};
        ftex[i] = rwa_texture_create(dev, &ts, why, sizeof why);
        if (!ftex[i]) {
            printf("DRAW src texture: %s\n", why);
            return;
        }
        unsigned char tx[4 * 4 * 4];
        for (int k = 0; k < 16; k++) {
            tx[k * 4] = 0;
            tx[k * 4 + 1] = 0x80;
            tx[k * 4 + 2] = 0;
            tx[k * 4 + 3] = 0x80;
        }
        unsigned o3[3] = {0, 0, 0}, s3[3] = {4, 4, 1};
        if (rwa_texture_write(ftex[i], 0, 0, o3, s3, tx, 16, why, sizeof why)) {
            printf("DRAW src write: %s\n", why);
            return;
        }
    }
    for (unsigned i = 0; i < ns; i++) {
        struct rwa_sampler_state ss = {.address = {0, 0, 0},
                                       .min_filter = 1,
                                       .mag_filter = 1,
                                       .mip_filter = 0,
                                       .compare_function = 0,
                                       .max_anisotropy = 1,
                                       .normalized_coordinates = 1,
                                       .lod_min = 0,
                                       .lod_max = 1000};
        fsmp[i] = rwa_sampler_create(dev, &ss, why, sizeof why);
        if (!fsmp[i]) {
            printf("DRAW sampler: %s\n", why);
            return;
        }
    }
    struct rwa_vertex_stream streams[2] = {{0}, {vb, 0}};
    struct rwa_draw d;
    memset(&d, 0, sizeof d);
    d.color = col;
    d.color_count = 1;
    d.primitive = 4; /* triangle strip */
    d.vertex_start = 0;
    d.vertex_count = 4;
    d.instance_count = 1;
    d.vertex.buffers = vbufs;
    d.vertex.buffer_count = nb;
    d.fragment.buffers = bufs;
    d.fragment.buffer_count = nb;
    d.vertex_streams = streams;
    d.vertex_stream_count = 2;
    d.fragment.textures = ftex;
    d.fragment.texture_count = nt;
    d.fragment.samplers = fsmp;
    d.fragment.sampler_count = ns;
    if (rwa_render_draw(r, &d, why, sizeof why)) {
        printf("DRAW refused: %.600s\n", why);
        return;
    }
    if (rwa_finish(dev, why, sizeof why)) {
        printf("DRAW finish: %s\n", why);
        return;
    }
    unsigned org[3] = {0, 0, 0}, size[3] = {64, 64, 1};
    static unsigned char px[64 * 64 * 4];
    if (rwa_texture_read(t, 0, 0, org, size, px, 64 * 4, why, sizeof why)) {
        printf("DRAW read: %s\n", why);
        return;
    }
    unsigned changed = 0;
    for (int i = 0; i < 64 * 64; i++)
        if (px[i * 4] != 0xff || px[i * 4 + 1] || px[i * 4 + 2]) changed++;
    const unsigned char *c = px + (32 * 64 + 32) * 4, *k = px + (2 * 64 + 2) * 4;
    printf("DRAW center bgra=%02x%02x%02x%02x corner bgra=%02x%02x%02x%02x changed=%u of 4096 (a half-size "
           "quad is 1024)\n",
           c[0], c[1], c[2], c[3], k[0], k[1], k[2], k[3], changed);
}

#include "rwa_replay.inc"

static int survey(struct rwa_device *dev, const char *libpath, const char *manifest) {
    int fd = open(libpath, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        perror(libpath);
        return 1;
    }
    void *data = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (data == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    void *ctx = ralloc_context(NULL);
    struct air_metallib lib;
    const char *err = NULL;
    if (!air_metallib_parse(ctx, data, (size_t)st.st_size, &lib, &err)) {
        printf("metallib: %s\n", err ? err : "?");
        return 1;
    }
    printf("metallib: %u functions\n", lib.num_functions);

    FILE *f = fopen(manifest, "r");
    if (!f) {
        perror(manifest);
        return 1;
    }
    char line[8192];
    unsigned npipes = 0, ok = 0, bad = 0;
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
            printf("S %s nc=%u\n", s->name, s->nc);
            const struct air_metallib_function *fn = NULL;
            for (unsigned i = 0; i < lib.num_functions; i++)
                if (lib.functions[i].name && !strcmp(lib.functions[i].name, s->base)) fn = &lib.functions[i];
            if (fn) {
                s->bcsize = fn->bitcode_size;
                s->bc = malloc(s->bcsize);
                memcpy(s->bc, fn->bitcode, s->bcsize);
                rwa_constants_register(s->bc, s->bcsize, s->c, s->nc);
            }
        } else if (tok[0][0] == 'P' && nt >= 5) {
            npipes++;
            struct spec *v = find_spec(tok[2]), *fs = find_spec(tok[3]);
            char why[1024] = "";
            if (!v || !fs || !v->bc || !fs->bc) {
                printf("SKIP %s (spec missing)\n", tok[1]);
                bad++;
                continue;
            }
            if (draw_label && strcmp(draw_label, tok[1])) continue; /* a draw test builds just its pipeline */
            struct rwa_render_shape shape;
            memset(&shape, 0, sizeof shape);
            shape.color_format[0] = (unsigned)atoi(tok[4]);
            shape.color_count = 1;
            shape.sample_count = 1;
            if (nt >= 12 && atoi(tok[5])) {
                shape.color_blend_count = 1;
                shape.color_blend[0] =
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
                    shape.vertex_attribute[a] =
                        (struct rwa_vertex_attribute){.format = b, .offset = c, .buffer_index = d};
                else if (tok[i][0] == 'l' && sscanf(tok[i] + 1, "%u:%u:%u:%u", &a, &b, &c, &d) == 4 &&
                         a < RWA_MAX_VERTEX_BUFFERS)
                    shape.vertex_layout[a] =
                        (struct rwa_vertex_layout){.stride = b, .step_function = c, .step_rate = d};
            }
            if (replay_dir) {
                if (npipes_t < 512) {
                    struct pipe_ent *pe = &pipes[npipes_t++];
                    snprintf(pe->label, sizeof pe->label, "%s", tok[1]);
                    pe->v = v;
                    pe->fs = fs;
                    pe->shape = shape;
                }
                continue;
            }
            printf("P %s\n", tok[1]);
            struct rwa_render_info info;
            memset(&info, 0, sizeof info);
            struct rwa_render *r = rwa_render_create(dev, v->bc, v->bcsize, v->base, fs->bc, fs->bcsize,
                                                     fs->base, &shape, &info, why, sizeof why);
            if (r) {
                ok++;
                printf("OK   %s\n", tok[1]);
                if (draw_label && !strcmp(draw_label, tok[1])) draw_test(dev, r, &info);
                rwa_render_destroy(r);
            } else {
                bad++;
                printf("FAIL %s: %.400s\n", tok[1], why);
            }
        }
    }
    if (replay_dir) replay(dev);
    printf("pipelines: %u, built %u, refused %u\n", npipes, ok, bad);
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
#ifndef GALLIUM_V3D
    setenv("RWA_SOFTWARE", "1", 0);
#endif
    char why[512] = "";
    struct rwa_device *dev = rwa_device_open(why, sizeof why);
    if (!dev) {
        printf("device_open: %s\n", why);
        return 1;
    }
    printf("device: %s\n", rwa_device_name(dev));
    int rc = basic(dev);
    if (argc >= 5 && !strcmp(argv[3], "replay")) {
        replay_dir = argv[4];
        for (int i = 5; i < argc && nreplay_files < 64; i++)
            replay_files[nreplay_files++] = argv[i];
        if (nreplay_files) replay_file = replay_files[0];
    } else if (argc >= 4)
        draw_label = argv[3];
    if (argc >= 3) rc |= survey(dev, argv[1], argv[2]);
    return rc;
}
