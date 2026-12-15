/*
 * Replay of WindowServer frame(s) recorded by the Metal plug-in (see malum_cap_* in MalumV3DMetal.m) through the
 * HakiOS/DarwinTV Metal-over-Gallium library (air_metal.c, MIT):
 *   rwa_smoke LIB MANIFEST replay DIR FRAME1 [FRAME2 ...]
 *
 * Persists render targets and textures across command buffers and frames keyed by the plug-in's texture IDs,
 * handles texture-view swizzles and pixel-format views natively via Gallium sampler views, classifies each render
 * target as DRAWABLE vs OFFSCREEN from PRESENT markers or render-graph dataflow, and writes PNG outputs.
 * Included into rwa_smoke.c.
 * SPDX-License-Identifier: MIT
 */
static const char *replay_dir;
static const char *replay_files[64];
static unsigned nreplay_files;
static const char *replay_file = "frame.txt";

struct pipe_ent {
    char label[160];
    struct spec *v, *fs;
    struct rwa_render_shape shape;
};
static struct pipe_ent pipes[512];
static unsigned npipes_t;

struct rp_rcache {
    const struct pipe_ent *pe;
    unsigned fmt;
    struct rwa_render *r;
    struct rwa_render_info info;
    struct rwa_texture_decl td[16];
    unsigned ntd;
    int tried;
    char why[600];
};
static struct rp_rcache rp_rcaches[512];
static unsigned rp_nrcache;

struct rtex {
    uint64_t id;
    struct rwa_texture *t;
    unsigned w, h, fmt;
    int is_rt;
    char blob[96];
    /* per-frame render-graph classification metadata */
    unsigned touched_frame;
    unsigned last_write_pass;
    unsigned last_read_by_other_pass;
    int read_by_other_rt;
    int presented;
    unsigned draw_count;
};
static struct rtex rtexs[1024];
static unsigned nrtex;

struct rtex_view {
    uint64_t base_id;
    unsigned fmt;
    unsigned sw;
    struct rwa_texture *t;
};
static struct rtex_view rviews[512];
static unsigned nrview;

struct bufent {
    char name[80];
    struct rwa_buffer *b;
};
static struct bufent bufcache[2048];
static unsigned nbufcache;

static struct rtex *rt_find(uint64_t id) {
    for (unsigned i = 0; i < nrtex; i++)
        if (rtexs[i].id == id) return &rtexs[i];
    return NULL;
}

static void rviews_drop_for(uint64_t base_id) {
    unsigned i = 0;
    while (i < nrview) {
        if (rviews[i].base_id == base_id) {
            rwa_texture_destroy(rviews[i].t);
            rviews[i] = rviews[--nrview];
        } else {
            i++;
        }
    }
}

static struct rwa_texture *rt_view_for(struct rtex *base, unsigned fmt, unsigned sw, char *why, size_t ws) {
    unsigned eff_fmt = fmt ? fmt : base->fmt;
    if (sw == 0x05040302u) sw = 0;
    if (eff_fmt == base->fmt && sw == 0) return base->t;
    for (unsigned i = 0; i < nrview; i++)
        if (rviews[i].base_id == base->id && rviews[i].fmt == eff_fmt && rviews[i].sw == sw)
            return rviews[i].t;
    if (nrview >= 512) {
        snprintf(why, ws, "texture view cache full");
        return NULL;
    }
    struct rwa_texture *v = rwa_texture_view_swizzle(base->t, eff_fmt, sw, why, ws);
    if (!v) return NULL;
    rviews[nrview++] = (struct rtex_view){.base_id = base->id, .fmt = eff_fmt, .sw = sw, .t = v};
    return v;
}

static void *blob_load(const char *name, size_t *len) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", replay_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc(n > 0 ? (size_t)n : 1);
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        p = NULL;
    }
    fclose(f);
    if (len) *len = (size_t)n;
    return p;
}

static struct rwa_buffer *buf_from_blob(struct rwa_device *dev, const char *name) {
    for (unsigned i = 0; i < nbufcache; i++)
        if (!strcmp(bufcache[i].name, name)) return bufcache[i].b;
    size_t n = 0;
    void *p = blob_load(name, &n);
    if (!p) return NULL;
    char why[300] = "";
    struct rwa_buffer *b = rwa_buffer_create(dev, n < 16 ? 16 : (n + 15) & ~(size_t)15, why, sizeof why);
    if (b) {
        memset(rwa_buffer_map(b), 0, rwa_buffer_size(b));
        memcpy(rwa_buffer_map(b), p, n);
    }
    free(p);
    if (nbufcache < 2048) {
        snprintf(bufcache[nbufcache].name, sizeof bufcache[0].name, "%s", name);
        bufcache[nbufcache++].b = b;
    }
    return b;
}

static unsigned replay_bpp(unsigned fmt) {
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

static int replay_blob_fits(size_t len, unsigned w, unsigned h, unsigned fmt, unsigned pitch) {
    size_t row = (size_t)w * replay_bpp(fmt);
    return w && h && pitch >= row && len >= row && h - 1 <= (len - row) / pitch;
}

static struct rtex *tex_new(struct rwa_device *dev, uint64_t id, unsigned w, unsigned h, unsigned fmt,
                            int is_rt, char *why, size_t ws) {
    if (nrtex >= 1024) {
        snprintf(why, ws, "texture table full");
        return NULL;
    }
    struct rwa_texture_shape sh = {.pixel_format = fmt,
                                   .type = 2,
                                   .width = w,
                                   .height = h,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = 1 | (is_rt ? 4 : 0)};
    struct rwa_texture *t = rwa_texture_create(dev, &sh, why, ws);
    if (!t) return NULL;
    struct rtex *e = &rtexs[nrtex++];
    memset(e, 0, sizeof *e);
    e->id = id;
    e->t = t;
    e->w = w;
    e->h = h;
    e->fmt = fmt;
    e->is_rt = is_rt;
    return e;
}

static void tex_replace_res(struct rwa_device *dev, struct rtex *e, unsigned w, unsigned h, unsigned fmt,
                            int is_rt, char *why, size_t ws) {
    rwa_finish(dev, why, ws);
    rviews_drop_for(e->id);
    rwa_texture_destroy(e->t);
    struct rwa_texture_shape sh = {.pixel_format = fmt,
                                   .type = 2,
                                   .width = w,
                                   .height = h,
                                   .depth = 1,
                                   .array_length = 1,
                                   .mip_levels = 1,
                                   .sample_count = 1,
                                   .usage = 1 | (is_rt ? 4 : 0)};
    e->t = rwa_texture_create(dev, &sh, why, ws);
    e->w = w;
    e->h = h;
    e->fmt = fmt;
    e->is_rt = is_rt;
    e->blob[0] = 0;
}

static float half_to_f(uint16_t h) {
    unsigned e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0    ? m * (1.0f / 16777216.0f)
              : e == 31 ? 65504.0f
                        : (1.0f + m / 1024.0f) * (float)(1u << (e < 15 ? 0 : e - 15)) /
                              (e < 15 ? (float)(1u << (15 - e)) : 1.0f);
    return h & 0x8000 ? -v : v;
}

enum rp_texture_kind {
    RP_TEXTURE_UNBOUND,
    RP_TEXTURE_TARGET,
    RP_TEXTURE_BLOB,
    RP_TEXTURE_UNCAPTURED,
};

struct rp_state {
    char label[200];
    unsigned prim, start, count, indexed, itype, inst;
    long bv;
    char ibl[96];
    int have_vp, have_sc;
    float vp[6];
    unsigned sc[4];
    char vb[16][96], fb[16][96];
    struct {
        enum rp_texture_kind kind;
        uint64_t id;
        unsigned w, h, fmt, pitch, sw;
        char blob[96], alpha[96];
    } ft[32];
};

static unsigned rp_ndraw, rp_ok, rp_nopipe, rp_refused;
static char rp_sentences[32][220];
static unsigned rp_sentence_n[32], rp_nsent;

static void rp_note(const char *label, const char *why) {
    char key[220];
    snprintf(key, sizeof key, "%.60s: %.150s", label, why);
    for (unsigned i = 0; i < rp_nsent; i++)
        if (!strcmp(rp_sentences[i], key)) {
            rp_sentence_n[i]++;
            return;
        }
    if (rp_nsent < 32) {
        snprintf(rp_sentences[rp_nsent], sizeof rp_sentences[0], "%s", key);
        rp_sentence_n[rp_nsent++] = 1;
    }
}

static struct rwa_texture *rp_dummy_tex(struct rwa_device *dev, unsigned type, unsigned element) {
    static struct rwa_texture *cache[2][3];
    unsigned ti = type == 7 ? 1 : 0, ei = element == RWA_ELEMENT_INT    ? 1
                                          : element == RWA_ELEMENT_UINT ? 2
                                                                        : 0;
    if (type != 2 && type != 7) return NULL;
    if (cache[ti][ei]) return cache[ti][ei];
    char why[400] = "";
    unsigned fmt = ei == 1 ? 74 : ei == 2 ? 73 : 70;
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
    if (!t) return NULL;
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
    rwa_texture_write(t, 0, 0, o3, s3, px, n * 4, why, sizeof why);
    return cache[ti][ei] = t;
}

static struct rp_rcache *rp_render_for(struct rwa_device *dev, const struct pipe_ent *pe, unsigned fmt) {
    for (unsigned i = 0; i < rp_nrcache; i++)
        if (rp_rcaches[i].pe == pe && rp_rcaches[i].fmt == fmt) return &rp_rcaches[i];
    if (rp_nrcache >= 512) return NULL;
    struct rp_rcache *rc = &rp_rcaches[rp_nrcache++];
    memset(rc, 0, sizeof *rc);
    rc->pe = pe;
    rc->fmt = fmt;
    rc->tried = 1;
    struct rwa_render_shape shape = pe->shape;
    shape.color_format[0] = fmt;
    rc->r = rwa_render_create(dev, pe->v->bc, pe->v->bcsize, pe->v->base, pe->fs->bc, pe->fs->bcsize,
                              pe->fs->base, &shape, &rc->info, rc->why, sizeof rc->why);
    if (rc->r) {
        char w2[400] = "";
        if (rwa_module_textures(dev, pe->fs->bc, pe->fs->bcsize, pe->fs->base, rc->td, 16, &rc->ntd, w2,
                                sizeof w2))
            rc->ntd = 0;
    }
    return rc;
}

static void rp_exec(struct rwa_device *dev, struct rp_state *s, struct rtex *cur, unsigned pass_seq) {
    char why[1024] = "";
    rp_ndraw++;
    const struct pipe_ent *pe = NULL;
    for (unsigned i = 0; i < npipes_t; i++)
        if (!strcmp(pipes[i].label, s->label)) {
            pe = &pipes[i];
            break;
        }
    if (!pe) {
        rp_nopipe++;
        rp_note(s->label, "no pipeline in the manifest");
        return;
    }
    if (!cur || !cur->t) {
        rp_refused++;
        rp_note(s->label, "no render target");
        return;
    }
    struct rp_rcache *rc = rp_render_for(dev, pe, cur->fmt);
    if (!rc || !rc->r) {
        rp_refused++;
        rp_note(s->label, rc ? rc->why : "pipeline cache full");
        return;
    }

    struct rwa_buffer *vbufs[16] = {0}, *fbufs[16] = {0};
    struct rwa_vertex_stream streams[16];
    memset(streams, 0, sizeof streams);
    unsigned nvb = 0, nfb = 0, nstreams = 0;
    int is_stream[16] = {0};
    for (unsigned k = 0; k < RWA_MAX_VERTEX_ATTRIBUTES; k++)
        if (pe->shape.vertex_attribute[k].format && pe->shape.vertex_attribute[k].buffer_index < 16) {
            unsigned bi = pe->shape.vertex_attribute[k].buffer_index;
            is_stream[bi] = 1;
            if (bi + 1 > nstreams) nstreams = bi + 1;
        }
    for (unsigned i = 0; i < 16; i++) {
        if (s->vb[i][0]) {
            struct rwa_buffer *b = buf_from_blob(dev, s->vb[i]);
            if (is_stream[i])
                streams[i].buffer = b;
            else {
                vbufs[i] = b;
                nvb = i + 1;
            }
        }
        if (s->fb[i][0]) {
            fbufs[i] = buf_from_blob(dev, s->fb[i]);
            nfb = i + 1;
        }
    }
    struct rwa_texture *ftex[32] = {0};
    unsigned nft = 0;
    for (unsigned i = 0; i < 32; i++) {
        if (s->ft[i].kind == RP_TEXTURE_UNBOUND) continue;
        if (s->ft[i].kind == RP_TEXTURE_UNCAPTURED) {
            rp_refused++;
            snprintf(why, sizeof why, "texture slot %u was bound but its contents were not captured", i);
            rp_note(s->label, why);
            return;
        }
        struct rtex *e = rt_find(s->ft[i].id);
        if (s->ft[i].kind == RP_TEXTURE_BLOB) {
            int need_upload = !e || strcmp(e->blob, s->ft[i].blob) != 0 || e->w != s->ft[i].w ||
                              e->h != s->ft[i].h || e->fmt != s->ft[i].fmt;
            /* If this ID is already a live GPU render target from an earlier pass/frame and
             * RWA_REPLAY_PERSIST_RT=1 is set, sample the GPU RT instead of stale CPU blob. */
            if (e && e->is_rt && getenv("RWA_REPLAY_PERSIST_RT") && atoi(getenv("RWA_REPLAY_PERSIST_RT")))
                need_upload = 0;
            if (need_upload) {
                size_t n = 0;
                void *p = blob_load(s->ft[i].blob, &n);
                unsigned fmt = s->ft[i].fmt, pitch = s->ft[i].pitch;
                if (!p || !replay_blob_fits(n, s->ft[i].w, s->ft[i].h, fmt, pitch)) {
                    free(p);
                    rp_refused++;
                    rp_note(s->label, "missing or short sampled texture blob");
                    return;
                }
                if (!e) {
                    e = tex_new(dev, s->ft[i].id, s->ft[i].w, s->ft[i].h, fmt, 0, why, sizeof why);
                    if (!e) {
                        free(p);
                        rp_refused++;
                        rp_note(s->label, why);
                        return;
                    }
                } else if (e->w != s->ft[i].w || e->h != s->ft[i].h || e->fmt != fmt) {
                    tex_replace_res(dev, e, s->ft[i].w, s->ft[i].h, fmt, 0, why, sizeof why);
                    if (!e->t) {
                        free(p);
                        rp_refused++;
                        rp_note(s->label, why);
                        return;
                    }
                } else {
                    rwa_finish(dev, why, sizeof why);
                }
                unsigned o3[3] = {0, 0, 0}, s3[3] = {e->w, e->h, 1};
                int wrc = rwa_texture_write(e->t, 0, 0, o3, s3, p, pitch, why, sizeof why);
                free(p);
                if (wrc) {
                    rp_refused++;
                    rp_note(s->label, why);
                    return;
                }
                snprintf(e->blob, sizeof e->blob, "%s", s->ft[i].blob);
            }
        }
        if (!e || !e->t || (s->ft[i].kind == RP_TEXTURE_TARGET && !e->is_rt)) {
            rp_refused++;
            snprintf(why, sizeof why,
                     "texture slot %u refers to render target %llu with no recorded producer", i,
                     (unsigned long long)s->ft[i].id);
            rp_note(s->label, why);
            return;
        }
        if (e->is_rt && e->id != cur->id) {
            e->read_by_other_rt = 1;
            e->last_read_by_other_pass = pass_seq;
        }
        unsigned view_fmt = s->ft[i].kind == RP_TEXTURE_TARGET ? s->ft[i].fmt : 0;
        struct rwa_texture *sampled = rt_view_for(e, view_fmt, s->ft[i].sw, why, sizeof why);
        if (!sampled) {
            rp_refused++;
            rp_note(s->label, why);
            return;
        }
        ftex[i] = sampled;
        if (i + 1 > nft) nft = i + 1;
    }
    for (unsigned k = 0; k < rc->ntd; k++) {
        unsigned ix = rc->td[k].index;
        if (ix >= 32) continue;
        unsigned ty = rc->td[k].type_known ? rc->td[k].type : 2;
        if (ftex[ix] && ty == 2) continue;
        struct rwa_texture *dt = rp_dummy_tex(dev, ty, rc->td[k].element);
        if (!dt) {
            rp_refused++;
            rp_note(s->label, "unsupported texture kind");
            return;
        }
        ftex[ix] = dt;
        if (ix + 1 > nft) nft = ix + 1;
    }
    struct rwa_sampler *fsmp[16] = {0};
    static struct rwa_sampler *dflt;
    if (!dflt) {
        struct rwa_sampler_state ss = {.address = {0, 0, 0},
                                       .min_filter = 1,
                                       .mag_filter = 1,
                                       .mip_filter = 0,
                                       .compare_function = 0,
                                       .max_anisotropy = 1,
                                       .normalized_coordinates = 1,
                                       .lod_min = 0,
                                       .lod_max = 1000};
        dflt = rwa_sampler_create(dev, &ss, why, sizeof why);
    }
    unsigned ns = rc->info.fragment_samplers > 16 ? 16 : rc->info.fragment_samplers;
    for (unsigned i = 0; i < ns; i++)
        fsmp[i] = dflt;

    struct rwa_texture *const col[1] = {cur->t};
    struct rwa_draw d;
    memset(&d, 0, sizeof d);
    d.color = col;
    d.color_count = 1;
    d.primitive = s->prim;
    d.vertex_start = s->indexed ? 0 : s->start;
    d.vertex_count = s->count;
    d.instance_count = s->inst ? s->inst : 1;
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
    if (s->indexed) {
        d.index_buffer = s->ibl[0] && s->ibl[0] != '-' ? buf_from_blob(dev, s->ibl) : NULL;
        d.index_type = s->itype;
        d.base_vertex = (int)s->bv;
        if (!d.index_buffer) {
            rp_refused++;
            rp_note(s->label, "index data not captured");
            return;
        }
    }
    if (s->have_vp) d.viewport = s->vp;
    if (s->have_sc) d.scissor = s->sc;
    if (rwa_render_draw(rc->r, &d, why, sizeof why)) {
        rp_refused++;
        rp_note(s->label, why);
        return;
    }
    cur->draw_count++;
    rp_ok++;
}

static void rp_put_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static int rp_png_chunk(FILE *f, const char tag[4], const unsigned char *data, uint32_t len) {
    unsigned char hdr[8], crcbuf[4];
    rp_put_be32(hdr, len);
    memcpy(hdr + 4, tag, 4);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, (const Bytef *)tag, 4);
    if (len) crc = crc32(crc, (const Bytef *)data, len);
    rp_put_be32(crcbuf, (uint32_t)crc);
    return fwrite(hdr, 1, 8, f) == 8 && (!len || fwrite(data, 1, len, f) == len) &&
                   fwrite(crcbuf, 1, 4, f) == 4
               ? 0
               : -1;
}

static int rp_write_png_rgb(const char *path, unsigned w, unsigned h, const unsigned char *rgb) {
    size_t row = 1 + (size_t)w * 3, raw_len = row * h;
    unsigned char *raw = malloc(raw_len);
    if (!raw) return -1;
    for (unsigned y = 0; y < h; y++) {
        raw[y * row] = 0;
        memcpy(raw + y * row + 1, rgb + (size_t)y * w * 3, (size_t)w * 3);
    }
    uLongf zlen = compressBound((uLong)raw_len);
    unsigned char *zbuf = malloc(zlen);
    if (!zbuf) {
        free(raw);
        return -1;
    }
    int zrc = compress2(zbuf, &zlen, raw, (uLong)raw_len, 1);
    free(raw);
    if (zrc != Z_OK) {
        free(zbuf);
        return -1;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(zbuf);
        return -1;
    }
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    unsigned char ihdr[13] = {0};
    rp_put_be32(ihdr, w);
    rp_put_be32(ihdr + 4, h);
    ihdr[8] = 8;
    ihdr[9] = 2;
    int rc = fwrite(sig, 1, 8, f) == 8 && rp_png_chunk(f, "IHDR", ihdr, 13) == 0 &&
                     rp_png_chunk(f, "IDAT", zbuf, (uint32_t)zlen) == 0 &&
                     rp_png_chunk(f, "IEND", NULL, 0) == 0
                 ? 0
                 : -1;
    fclose(f);
    free(zbuf);
    return rc;
}

/* Classify an RT touched in this frame:
 *   1 = DRAWABLE (explicitly PRESENTed, or a render-graph sink whose final write was never
 *       consumed as an input texture by a subsequent pass targeting a different RT)
 *   0 = OFFSCREEN intermediate layer (consumed by another RT after its final write) */
static int rp_rt_is_sink(const struct rtex *e) {
    if (e->presented) return 1;
    return !e->read_by_other_rt || e->last_write_pass > e->last_read_by_other_pass;
}

static int rp_rt_rank_better(const struct rtex *a, const struct rtex *b) {
    if (a->presented != b->presented) return a->presented > b->presented;
    int sa = rp_rt_is_sink(a), sb = rp_rt_is_sink(b);
    if (sa != sb) return sa > sb;
    if (a->last_write_pass != b->last_write_pass) return a->last_write_pass > b->last_write_pass;
    return (uint64_t)a->w * a->h > (uint64_t)b->w * b->h;
}

static void rp_dump(struct rwa_device *dev, unsigned frame_idx) {
    char why[300] = "";
    if (rwa_finish(dev, why, sizeof why)) printf("replay finish: %s\n", why);
    const char *out_dir = getenv("RWA_REPLAY_OUT");
    if (!out_dir || !*out_dir) out_dir = "/private/tmp";
    unsigned order[1024], n = 0;
    for (unsigned i = 0; i < nrtex; i++)
        if (rtexs[i].is_rt && rtexs[i].touched_frame == frame_idx) order[n++] = i;
    for (unsigned a = 0; a < n; a++)
        for (unsigned b = a + 1; b < n; b++)
            if (rp_rt_rank_better(&rtexs[order[b]], &rtexs[order[a]])) {
                unsigned t = order[a];
                order[a] = order[b];
                order[b] = t;
            }
    unsigned shown = 0;
    for (unsigned k = 0; k < n && shown < 8; k++) {
        struct rtex *e = &rtexs[order[k]];
        const char *role = (k == 0 && rp_rt_is_sink(e)) ? "DRAWABLE" : "OFFSCREEN";
        unsigned bpp = replay_bpp(e->fmt);
        unsigned char *px = malloc((size_t)e->w * e->h * bpp);
        unsigned o3[3] = {0, 0, 0}, s3[3] = {e->w, e->h, 1};
        if (!px || rwa_texture_read(e->t, 0, 0, o3, s3, px, e->w * bpp, why, sizeof why)) {
            printf("replay read %ux%u fmt %u: %s\n", e->w, e->h, e->fmt, why);
            free(px);
            continue;
        }
        char path[512];
        int len = snprintf(path, sizeof path, "%s/rwa_replay_%s_%u.png", out_dir, replay_file, shown);
        if (len < 0 || (size_t)len >= sizeof path) {
            free(px);
            return;
        }
        unsigned char *rgb = malloc((size_t)e->w * e->h * 3);
        if (rgb) {
            for (unsigned i = 0; i < e->w * e->h; i++) {
                unsigned char *o = rgb + (size_t)i * 3;
                if (e->fmt == 115 || e->fmt == 550 || e->fmt == 551) {
                    const uint16_t *h = (const uint16_t *)(px + (size_t)i * 8);
                    for (int c = 0; c < 3; c++) {
                        float v = half_to_f(h[c]);
                        v = v < 0 ? 0 : v > 1 ? 1 : v;
                        o[c] = (unsigned char)(v * 255.0f + 0.5f);
                    }
                } else if (e->fmt == 70 || e->fmt == 71) {
                    o[0] = px[i * 4];
                    o[1] = px[i * 4 + 1];
                    o[2] = px[i * 4 + 2];
                } else if (bpp == 1) {
                    o[0] = o[1] = o[2] = px[i];
                } else if (bpp == 2) {
                    o[0] = px[i * 2];
                    o[1] = px[i * 2 + 1];
                    o[2] = 0;
                } else {
                    o[0] = px[i * 4 + 2];
                    o[1] = px[i * 4 + 1];
                    o[2] = px[i * 4];
                }
            }
            if (rp_write_png_rgb(path, e->w, e->h, rgb) == 0) {
                printf("replay wrote %s (%ux%u fmt %u rt=%llu [%s] draws=%u)\n", path, e->w, e->h, e->fmt,
                       (unsigned long long)e->id, role, e->draw_count);
                shown++;
            } else {
                printf("replay png write failed: %s\n", path);
            }
            free(rgb);
        }
        free(px);
    }
}

static void replay_one(struct rwa_device *dev, const char *fname, unsigned frame_idx) {
    replay_file = fname;
    rp_ndraw = rp_ok = rp_nopipe = rp_refused = rp_nsent = 0;
    for (unsigned i = 0; i < nrtex; i++) {
        rtexs[i].last_write_pass = 0;
        rtexs[i].last_read_by_other_pass = 0;
        rtexs[i].read_by_other_rt = 0;
        rtexs[i].presented = 0;
        rtexs[i].draw_count = 0;
    }

    char path[512], line[2048], why[600] = "";
    snprintf(path, sizeof path, "%s/%s", replay_dir, fname);
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        return;
    }
    int persist_rt = getenv("RWA_REPLAY_PERSIST_RT") && atoi(getenv("RWA_REPLAY_PERSIST_RT"));
    struct rp_state s;
    memset(&s, 0, sizeof s);
    struct rtex *cur = NULL;
    unsigned npass = 0, pitch = 0;
    int awaiting_init = 0, cur_was_fresh = 0;
    while (fgets(line, sizeof line, f)) {
        char *t[24];
        unsigned nt = 0;
        for (char *p = strtok(line, " \r\n"); p && nt < 24; p = strtok(NULL, " \r\n"))
            t[nt++] = p;
        if (!nt) continue;
        if (awaiting_init && strcmp(t[0], "RTINIT")) {
            rp_note("pass load", "initial render-target contents were not captured");
            awaiting_init = 0;
        }
        if (!strcmp(t[0], "PASS") && nt >= 11) {
            npass++;
            uint64_t id = strtoull(t[1], NULL, 10);
            unsigned w = (unsigned)atoi(t[2]), h = (unsigned)atoi(t[3]), fmt = (unsigned)atoi(t[4]),
                     load = (unsigned)atoi(t[6]);
            cur = rt_find(id);
            int fresh = 0;
            if (cur && (cur->w != w || cur->h != h || cur->fmt != fmt)) {
                tex_replace_res(dev, cur, w, h, fmt, 1, why, sizeof why);
                fresh = 1;
            }
            if (!cur) {
                cur = tex_new(dev, id, w, h, fmt, 1, why, sizeof why);
                fresh = 1;
                if (!cur) {
                    printf("PASS texture %ux%u fmt %u: %s\n", w, h, fmt, why);
                    continue;
                }
            }
            cur->is_rt = 1;
            cur->touched_frame = frame_idx;
            cur->last_write_pass = npass;
            cur_was_fresh = fresh;
            pitch = (unsigned)strtoul(t[5], NULL, 10);
            awaiting_init = fresh && load == 1;
            struct rwa_texture *const col[1] = {cur->t};
            float c4[1][4] = {{(float)atof(t[7]), (float)atof(t[8]), (float)atof(t[9]), (float)atof(t[10])}};
            if (load == 2 || (fresh && load != 1)) {
                if (load != 2) memset(c4, 0, sizeof c4);
                if (rwa_clear_pass(col, 1, 1, c4, NULL, NULL, NULL, why, sizeof why))
                    printf("PASS clear: %s\n", why);
            }
        } else if (!strcmp(t[0], "RTINIT") && nt >= 2 && cur) {
            awaiting_init = 0;
            if (!cur_was_fresh && persist_rt) {
                /* Preserve GPU-rendered contents from an earlier frame in continuous replay mode. */
                continue;
            }
            size_t n = 0;
            void *p = blob_load(t[1], &n);
            unsigned o3[3] = {0, 0, 0}, s3[3] = {cur->w, cur->h, 1};
            if (!p || !replay_blob_fits(n, cur->w, cur->h, cur->fmt, pitch))
                rp_note("pass load", "missing or short initial render-target blob");
            else if (rwa_texture_write(cur->t, 0, 0, o3, s3, p, pitch, why, sizeof why))
                rp_note("pass load", why);
            free(p);
        } else if (!strcmp(t[0], "PRESENT") && nt >= 2) {
            uint64_t id = strtoull(t[1], NULL, 10);
            struct rtex *pt = rt_find(id);
            if (pt) {
                pt->presented = 1;
                pt->touched_frame = frame_idx;
            }
        } else if (!strcmp(t[0], "CB_END")) {
            /* Command-buffer boundary: flush queued GPU work so subsequent CBs see finished RTs. */
            rwa_finish(dev, why, sizeof why);
        } else if (!strcmp(t[0], "DRAW") && nt >= 11) {
            memset(&s, 0, sizeof s);
            snprintf(s.label, sizeof s.label, "%s", t[1]);
            s.prim = (unsigned)atoi(t[2]);
            s.start = (unsigned)atoi(t[3]);
            s.count = (unsigned)atoi(t[4]);
            s.indexed = (unsigned)atoi(t[5]);
            s.itype = (unsigned)atoi(t[6]);
            snprintf(s.ibl, sizeof s.ibl, "%s", t[7]);
            s.inst = (unsigned)atoi(t[8]);
            s.bv = atol(t[9]);
        } else if (!strcmp(t[0], "VP") && nt >= 7) {
            s.have_vp = 1;
            for (int i = 0; i < 6; i++)
                s.vp[i] = (float)atof(t[1 + i]);
        } else if (!strcmp(t[0], "SC") && nt >= 5) {
            s.have_sc = 1;
            for (int i = 0; i < 4; i++)
                s.sc[i] = (unsigned)atoi(t[1 + i]);
        } else if ((!strcmp(t[0], "VB") || !strcmp(t[0], "FB")) && nt >= 3) {
            unsigned i = (unsigned)atoi(t[1]);
            if (i < 16) snprintf(t[0][0] == 'V' ? s.vb[i] : s.fb[i], 96, "%s", t[2]);
        } else if (!strcmp(t[0], "FT") && nt >= 3) {
            unsigned i = (unsigned)atoi(t[1]);
            if (i >= 32) continue;
            if (!strcmp(t[2], "RT") && nt >= 4) {
                s.ft[i].kind = RP_TEXTURE_TARGET;
                s.ft[i].id = strtoull(t[3], NULL, 10);
                s.ft[i].sw = nt >= 5 ? (unsigned)strtoul(t[4], NULL, 10) : 0;
                s.ft[i].fmt = nt >= 6 ? (unsigned)strtoul(t[5], NULL, 10) : 0;
            } else if (!strcmp(t[2], "NONE")) {
                s.ft[i].kind = RP_TEXTURE_UNCAPTURED;
            } else if (!strcmp(t[2], "TX") && nt >= 10) {
                s.ft[i].sw = nt >= 11 ? (unsigned)strtoul(t[10], NULL, 10) : 0;
                s.ft[i].kind = RP_TEXTURE_BLOB;
                s.ft[i].id = strtoull(t[3], NULL, 10);
                s.ft[i].w = (unsigned)atoi(t[4]);
                s.ft[i].h = (unsigned)atoi(t[5]);
                s.ft[i].fmt = (unsigned)atoi(t[6]);
                s.ft[i].pitch = (unsigned)atoi(t[7]);
                snprintf(s.ft[i].blob, 96, "%s", t[8]);
                snprintf(s.ft[i].alpha, 96, "%s", t[9]);
            }
        } else if (!strcmp(t[0], "END")) {
            rp_exec(dev, &s, cur, npass);
        }
    }
    if (awaiting_init) rp_note("pass load", "initial render-target contents were not captured");
    fclose(f);
    printf("replay %s: %u passes, %u draws: %u drawn, %u without a pipeline, %u refused\n", fname, npass,
           rp_ndraw, rp_ok, rp_nopipe, rp_refused);
    for (unsigned i = 0; i < rp_nsent; i++)
        printf("  x%u  %s\n", rp_sentence_n[i], rp_sentences[i]);
    rp_dump(dev, frame_idx);
}

static void replay(struct rwa_device *dev) {
    if (!nreplay_files) {
        replay_files[0] = replay_file;
        nreplay_files = 1;
    }
    for (unsigned i = 0; i < nreplay_files; i++)
        replay_one(dev, replay_files[i], i + 1);
}
