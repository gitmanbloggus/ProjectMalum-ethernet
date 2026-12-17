/*
 * Project Malum -- wire protocol between the WindowServer Metal plug-in (RavynV3DMetal, arm64e, freestanding) and the
 * GPU daemon (malum_gpud, arm64, Mesa v3d + the HakiOS/DarwinTV Metal-over-Gallium library).
 *
 * The plug-in sends rendering commands to one daemon. PRESENT replies with the damaged rectangle written
 * into MG_FB in the drawable's pixel format and at the shared row stride MG_FB_STRIDE. The plug-in copies it
 * back into the drawable.
 *
 * Everything is little-endian and naturally aligned; every payload begins with its struct, then the byte runs the
 * struct's *_len fields announce, in the order of the fields.
 * SPDX-License-Identifier: MIT
 */
#ifndef MALUM_GPU_PROTO_H
#define MALUM_GPU_PROTO_H
#include <stdint.h>

#define MG_SOCK                                                                                              \
    "/private/tmp/malum-gpu.sock" /* unused: WindowServer's sandbox refuses unix-socket connects (EPERM) */
/* The transport: two FIFOs, which the sandbox treats as files. The daemon keeps MG_REQ open read-write (so a client's
 * non-blocking write open succeeds exactly when the daemon runs) and answers on MG_REP. Every client begins with MG_HELLO,
 * which resets the daemon's state. */
#define MG_REQ "/private/tmp/malum-gpu.req"
#define MG_REP "/private/tmp/malum-gpu.rep"
#define MG_FB "/private/tmp/malum-gpu.fb"
#define MG_FB_STRIDE (4096u * 4u) /* bytes per row of the shared frame */
#define MG_FB_ROWS 2304u
#define MG_FB_SIZE ((size_t)MG_FB_STRIDE * MG_FB_ROWS)
#define MG_MAGIC 0x4d475055u /* 'MGPU' */

enum {
    MG_HELLO = 1, /* empty for legacy clients or uint32_t feature mask; accepted bits in mg_reply.draws */
    MG_PASS = 2,  /* a render pass begins on a target */
    MG_TEX = 3,   /* texture contents (new or changed) */
    MG_DRAW = 4,
    MG_PRESENT = 5, /* finish the queued work, answer with the damage rectangle */
    MG_REPLY = 6,
    MG_TEX_RELEASE = 7, /* uint64_t texture ID, when MG_CAP_TEX_RELEASE was accepted */
    MG_TEX_VIEW = 8,    /* struct mg_tex_view, when MG_CAP_TEX_VIEW was accepted */
    MG_COMPUTE = 9,     /* struct mg_compute + per-buffer payloads, when MG_CAP_COMPUTE was accepted */
    MG_TEX_LEVEL = 10,  /* struct mg_tex_level + level payload, when MG_CAP_TEX_LEVEL was accepted */
    MG_TEX_COPY = 11,   /* struct mg_tex_copy, when MG_CAP_TEX_COPY was accepted */
};

#define MG_CAP_TEX_RELEASE (1u << 0)
#define MG_CAP_TEX_VIEW (1u << 1)
#define MG_CAP_ISO_SHARE (1u << 2)
#define MG_CAP_COMPUTE (1u << 3)
#define MG_CAP_TEX_LEVEL (1u << 4)
#define MG_CAP_TEX_COPY (1u << 5)

struct mg_hdr {
    uint32_t magic, type, len, seq;
};

struct mg_pass {
    uint64_t id;
    uint32_t w, h, fmt, pitch;
    uint32_t load; /* MTLLoadAction: 0 dont care, 1 load, 2 clear */
    float clear[4];
    uint32_t
        init_len; /* bytes of initial contents that follow: only when the daemon has no such target and load == 1 */
    uint32_t flags; /* MG_PASS_PRESENT_LINEAR: this target is read back every frame; allocate it raster-order */
    uint32_t usage; /* MTLTextureUsage from the descriptor; 0 = unspecified (daemon uses its old defaults) */
    uint32_t mip_levels; /* MTLTextureDescriptor.mipmapLevelCount (0/1: just the base level) */
    uint32_t level;      /* MTLRenderPassColorAttachmentDescriptor.level (blur pyramid level) */
    uint32_t slice;      /* MTLRenderPassColorAttachmentDescriptor.slice */
};

#define MG_PASS_PRESENT_LINEAR 1u

struct mg_tex {
    uint64_t id;
    uint32_t w, h, fmt, pitch;
    uint32_t sw; /* MTLTextureSwizzleChannels, 0 for none */
    uint32_t len;
    uint32_t iosurface_id; /* with MG_CAP_ISO_SHARE and len == 0: shared IOSurface instead of payload */
    uint32_t usage; /* MTLTextureUsage from the descriptor; 0 = unspecified */
    uint32_t mip_levels; /* MTLTextureDescriptor.mipmapLevelCount (0/1: just the base level) */
};

struct mg_tex_view {
    uint64_t id;        /* view texture ID */
    uint64_t parent_id; /* backing texture or render target ID already on the daemon */
    uint32_t fmt;       /* MTLPixelFormat (0 = keep parent's format) */
    uint32_t sw;        /* MTLTextureSwizzleChannels (0 or 0x05040302 = identity) */
    uint32_t first_level; /* MTLTextureView levels.location */
    uint32_t level_count; /* MTLTextureView levels.length */
    uint32_t first_slice; /* MTLTextureView slices.location */
    uint32_t slice_count; /* MTLTextureView slices.length */
};

struct mg_tex_level {
    uint64_t id; /* texture already announced with MG_TEX */
    uint32_t level;
    uint32_t w, h; /* pixels at this level */
    uint32_t pitch;
    uint32_t len; /* bytes of payload that follow */
};

struct mg_tex_copy {
    uint64_t src_id, dst_id; /* both already known to the daemon */
    uint32_t src_level, dst_level;
    uint32_t src_x, src_y, dst_x, dst_y;
    uint32_t w, h;
};

struct mg_draw {
    char label[160];
    uint32_t prim, start, count, indexed, itype, inst;
    int32_t base_vertex;
    uint32_t has_vp, has_sc;
    float vp[6];
    uint32_t sc[4];
    uint32_t vb_len[16], fb_len[16]; /* bytes of each bound buffer, from its bound offset; 0: nothing bound */
    uint32_t ft_kind[32]; /* 0 none, 1 a render target the daemon has, 2 a texture sent with MG_TEX */
    uint64_t ft_id[32];
    uint64_t rt_id; /* the render target the draw is for */
    uint32_t ib_len;
    uint32_t rt_level; /* mip level of the render pass attachment */
    uint32_t rt_slice; /* slice of the render pass attachment */
};

struct mg_compute {
    char label[160];       /* specialized function name, matching a manifest S entry */
    uint32_t groups[3];    /* threadgroups per axis */
    uint32_t tg[3];        /* threads per threadgroup, per axis */
    uint32_t buf_len[16];  /* bytes of each bound buffer that follow the struct (0: unbound) */
    uint32_t tex_kind[16]; /* 0 none, 1 render target the daemon has, 2 a texture sent with MG_TEX */
    uint32_t tg_len[16];   /* threadgroup memory bytes per index (0: not set) */
    uint64_t tex_id[16];
    uint32_t ib_width, ib_height; /* MTLComputeCommandEncoder setImageblockWidth:height: (0: threadgroup size) */
};

struct mg_present {
    uint64_t id;
    uint32_t w, h;         /* of the target */
    uint32_t x, y, dw, dh; /* rectangle wanted; dw == 0: all of it */
    uint32_t iosurface_id; /* optional shared-present IOSurface, 0: through MG_FB */
    uint32_t pad;
};

struct mg_reply {
    uint32_t status;     /* 0 ok */
    uint32_t x, y, w, h; /* what was written to MG_FB, or to the shared IOSurface when direct != 0 */
    uint32_t draws, drawn, refused;
    uint32_t direct; /* 1: pixels went straight into the presented IOSurface */
};

#endif
