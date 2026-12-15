/* gen_v3d71_shaders.cpp — Compiles our core Hardware V3D 7.1.7 QPU Shader Suite
 * (3D Lit, 3D Textured+Lit, 2D Solid, 2D Bilinear BGRA8, 2D RGBA16F+sRGB, 2D Liquid Glass)
 * directly through Mesa's official Broadcom V3D 7.1.7 compiler (`v3d_compile`) +
 * `v3d_compute_vpm_config` into a standalone C header `v3d71_shaders_gen.h`.
 */
#include "compiler/glsl_types.h"
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "util/ralloc.h"
extern "C" {
#include "broadcom/common/v3d_device_info.h"
#include "broadcom/compiler/v3d_compiler.h"
#include "broadcom/qpu/qpu_disasm.h"
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

unsigned type_size_vec4(const struct glsl_type *type, bool /*bindless*/) {
    return (unsigned)glsl_count_attribute_slots(type, false);
}

void v3d_dbg(const char *msg, void *) {
    if (msg && msg[0]) std::fprintf(stderr, "  [v3d] %s\n", msg);
}

const nir_shader_compiler_options *get_nir_opts() {
    static const nir_shader_compiler_options opts = {
        .lower_fdiv = true,
        .lower_ffract = true,
        .lower_fmod = true,
        .lower_fpow = true,
        .lower_fsqrt = true,
        .lower_flrp16 = true,
        .lower_flrp32 = true,
        .lower_bitfield_extract = true,
        .lower_bitfield_insert = true,
        .lower_bitfield_reverse = true,
        .lower_bit_count = true,
        .lower_ifind_msb = true,
        .lower_ufind_msb = true,
        .lower_find_lsb = true,
        .lower_uadd_sat = true,
        .lower_usub_sat = true,
        .lower_iadd_sat = true,
        .lower_isign = true,
        .lower_mul_high = true,
        .lower_mul_2x32_64 = true,
        .lower_extract_byte = true,
        .lower_extract_word = true,
        .lower_insert_byte = true,
        .lower_insert_word = true,
        .lower_pack_half_2x16 = true,
        .lower_unpack_half_2x16 = true,
        .lower_pack_unorm_2x16 = true,
        .lower_pack_snorm_2x16 = true,
        .lower_unpack_unorm_2x16 = true,
        .lower_unpack_snorm_2x16 = true,
        .lower_pack_unorm_4x8 = true,
        .lower_pack_snorm_4x8 = true,
        .lower_unpack_unorm_4x8 = true,
        .lower_unpack_snorm_4x8 = true,
        .lower_pack_32_2x16 = true,
        .lower_pack_32_2x16_split = true,
        .lower_unpack_32_2x16_split = true,
        .lower_cs_local_id_to_index = true,
        .lower_device_index_to_zero = true,
        .lower_fquantize2f16 = true,
        .lower_to_scalar = true,
        .lower_interpolate_at = true,
        .has_fsub = true,
        .has_isub = true,
        .has_imul24 = true,
        .has_umul24 = true,
        .has_uclz = true,
        .max_unroll_iterations = 16,
    };
    return &opts;
}

/* Helper: load a float from UBO 0 at byte offset `off` */
nir_def *ubo_f32(nir_builder *b, uint32_t byte_off) {
    return nir_load_ubo(b, 1, 32, nir_imm_int(b, 0), nir_imm_int(b, byte_off),
                        .align_mul = 4, .align_offset = 0, .range_base = byte_off, .range = 4);
}
nir_def *ubo_vec4(nir_builder *b, uint32_t byte_off) {
    return nir_load_ubo(b, 4, 32, nir_imm_int(b, 0), nir_imm_int(b, byte_off),
                        .align_mul = 16, .align_offset = 0, .range_base = byte_off, .range = 16);
}
nir_def *ubo_u32(nir_builder *b, uint32_t byte_off) {
    return ubo_f32(b, byte_off);
}

/* Helper: load u32 from SSBO 0 at dynamic byte offset */
nir_def *ssbo_u32(nir_builder *b, nir_def *byte_off) {
    return nir_load_ssbo(b, 1, 32, nir_imm_int(b, 0), byte_off, .align_mul = 4, .align_offset = 0);
}

/* Unpack BGRA8888 u32 (little-endian: B=[7:0], G=[15:8], R=[23:16], A=[31:24]) -> vec4(R,G,B,A) in 0..1 */
nir_def *unpack_bgra8(nir_builder *b, nir_def *p) {
    nir_def *inv255 = nir_imm_float(b, 1.0f / 255.0f);
    nir_def *blue  = nir_fmul(b, nir_u2f32(b, nir_iand_imm(b, p, 0xff)), inv255);
    nir_def *green = nir_fmul(b, nir_u2f32(b, nir_iand_imm(b, nir_ushr_imm(b, p, 8), 0xff)), inv255);
    nir_def *red   = nir_fmul(b, nir_u2f32(b, nir_iand_imm(b, nir_ushr_imm(b, p, 16), 0xff)), inv255);
    nir_def *alpha = nir_fmul(b, nir_u2f32(b, nir_ushr_imm(b, p, 24)), inv255);
    return nir_vec4(b, red, green, blue, alpha);
}

/* Sample linear BGRA8 texture in SSBO 0 at integer pixel (ix, iy) clamped to [0..w-1, 0..h-1].
 * UBO 0 layout: u0=width(u32), u4=height(u32), u8=pitch_u32(u32), u12=flags(u32) */
nir_def *fetch_bgra8_clamped(nir_builder *b, nir_def *ix, nir_def *iy,
                             nir_def *w_m1, nir_def *h_m1, nir_def *pitch_u32) {
    nir_def *cx = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, ix, w_m1));
    nir_def *cy = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, iy, h_m1));
    nir_def *idx = nir_iadd(b, nir_imul(b, cy, pitch_u32), cx);
    nir_def *off = nir_ishl_imm(b, idx, 2);
    return unpack_bgra8(b, ssbo_u32(b, off));
}

/* Full 2x2 hardware-QPU bilinear sample of linear BGRA8 texture in SSBO 0 at normalized UV (0..1) */
nir_def *sample_bgra8_bilinear(nir_builder *b, nir_def *u, nir_def *v,
                               nir_def *w_f, nir_def *h_f,
                               nir_def *w_m1, nir_def *h_m1, nir_def *pitch_u32) {
    nir_def *fx = nir_fsub(b, nir_fmul(b, u, w_f), nir_imm_float(b, 0.5f));
    nir_def *fy = nir_fsub(b, nir_fmul(b, v, h_f), nir_imm_float(b, 0.5f));
    nir_def *flx = nir_ffloor(b, fx);
    nir_def *fly = nir_ffloor(b, fy);
    nir_def *tx = nir_fsub(b, fx, flx);
    nir_def *ty = nir_fsub(b, fy, fly);
    nir_def *x0 = nir_f2i32(b, flx);
    nir_def *y0 = nir_f2i32(b, fly);
    nir_def *x1 = nir_iadd_imm(b, x0, 1);
    nir_def *y1 = nir_iadd_imm(b, y0, 1);

    nir_def *c00 = fetch_bgra8_clamped(b, x0, y0, w_m1, h_m1, pitch_u32);
    nir_def *c10 = fetch_bgra8_clamped(b, x1, y0, w_m1, h_m1, pitch_u32);
    nir_def *c01 = fetch_bgra8_clamped(b, x0, y1, w_m1, h_m1, pitch_u32);
    nir_def *c11 = fetch_bgra8_clamped(b, x1, y1, w_m1, h_m1, pitch_u32);

    nir_def *top = nir_flrp(b, c00, c10, tx);
    nir_def *bot = nir_flrp(b, c01, c11, tx);
    return nir_flrp(b, top, bot, ty);
}

/* =========================================================================
 * 1. 2D Compositor Vertex Shader (pos_ndc, uv, color)
 * ========================================================================= */
nir_shader *make_2d_vs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_VERTEX, get_nir_opts(), "p2d_vs");
    nir_variable *in_pos = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec_type(2), "in_pos");
    in_pos->data.location = VERT_ATTRIB_GENERIC0;
    in_pos->data.driver_location = 0;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec_type(2), "in_uv");
    in_uv->data.location = VERT_ATTRIB_GENERIC1;
    in_uv->data.driver_location = 1;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "in_col");
    in_col->data.location = VERT_ATTRIB_GENERIC2;
    in_col->data.driver_location = 2;

    nir_variable *out_pos = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "gl_Position");
    out_pos->data.location = VARYING_SLOT_POS;
    out_pos->data.driver_location = 0;

    nir_variable *out_uv = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "v_uv");
    out_uv->data.location = VARYING_SLOT_VAR0;
    out_uv->data.driver_location = 1;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "v_col");
    out_col->data.location = VARYING_SLOT_VAR1;
    out_col->data.driver_location = 2;

    nir_def *p = nir_load_var(&b, in_pos);
    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *col = nir_load_var(&b, in_col);

    nir_store_var(&b, out_pos,
                  nir_vec4(&b, nir_channel(&b, p, 0), nir_channel(&b, p, 1),
                           nir_imm_float(&b, 0.0f), nir_imm_float(&b, 1.0f)), 0xf);
    nir_store_var(&b, out_uv,
                  nir_vec4(&b, nir_channel(&b, uv, 0), nir_channel(&b, uv, 1),
                           nir_imm_float(&b, 0.0f), nir_imm_float(&b, 0.0f)), 0xf);
    nir_store_var(&b, out_col, col, 0xf);
    return b.shader;
}

/* 2D Solid / Gradient Fragment Shader */
nir_shader *make_2d_solid_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_solid_fs");
    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 0;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_store_var(&b, out_col, nir_load_var(&b, in_col), 0xf);
    return b.shader;
}

/* 2D Hardware Bilinear Linear-BGRA8 Compositor Fragment Shader (Zero-Copy IOSurface!) */
nir_shader *make_2d_tex_bgra_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_tex_bgra_fs");
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 1;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *tint = nir_load_var(&b, in_col);
    nir_def *w_u = ubo_u32(&b, 0);
    nir_def *h_u = ubo_u32(&b, 4);
    nir_def *pitch_u32 = ubo_u32(&b, 8);
    nir_def *w_m1 = nir_iadd_imm(&b, w_u, -1);
    nir_def *h_m1 = nir_iadd_imm(&b, h_u, -1);

    nir_def *tex = sample_bgra8_bilinear(&b, nir_channel(&b, uv, 0), nir_channel(&b, uv, 1),
                                         nir_u2f32(&b, w_u), nir_u2f32(&b, h_u),
                                         w_m1, h_m1, pitch_u32);
    nir_store_var(&b, out_col, nir_fmul(&b, tex, tint), 0xf);
    return b.shader;
}

/* 2D Hardware Liquid Glass 5-Tap Blur + Tint + Fresnel Specular Border (Zero-Copy IOSurface!)
 * UBO 0 layout:
 *   0: w(u32), 4: h(u32), 8: pitch_u32(u32), 12: blur_radius_px(f32)
 *   16: tint_rgba (vec4)
 *   32: spec_strength(f32), 36: pad, 40: pad, 44: pad
 */
nir_shader *make_2d_glass_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_glass_fs");
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 1;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *w_u = ubo_u32(&b, 0);
    nir_def *h_u = ubo_u32(&b, 4);
    nir_def *pitch_u32 = ubo_u32(&b, 8);
    nir_def *rad_i = nir_f2i32(&b, ubo_f32(&b, 12));
    nir_def *tint = ubo_vec4(&b, 16);
    nir_def *w_m1 = nir_iadd_imm(&b, w_u, -1);
    nir_def *h_m1 = nir_iadd_imm(&b, h_u, -1);

    nir_def *cx = nir_f2i32(&b, nir_fmul(&b, nir_channel(&b, uv, 0), nir_u2f32(&b, w_u)));
    nir_def *cy = nir_f2i32(&b, nir_fmul(&b, nir_channel(&b, uv, 1), nir_u2f32(&b, h_u)));

    nir_def *c0 = fetch_bgra8_clamped(&b, cx, cy, w_m1, h_m1, pitch_u32);
    nir_def *c1 = fetch_bgra8_clamped(&b, nir_iadd(&b, cx, rad_i), cy, w_m1, h_m1, pitch_u32);
    nir_def *c2 = fetch_bgra8_clamped(&b, nir_isub(&b, cx, rad_i), cy, w_m1, h_m1, pitch_u32);
    nir_def *c3 = fetch_bgra8_clamped(&b, cx, nir_iadd(&b, cy, rad_i), w_m1, h_m1, pitch_u32);
    nir_def *c4 = fetch_bgra8_clamped(&b, cx, nir_isub(&b, cy, rad_i), w_m1, h_m1, pitch_u32);

    nir_def *sum = nir_fadd(&b, nir_fmul_imm(&b, c0, 0.28f),
                            nir_fmul_imm(&b, nir_fadd(&b, nir_fadd(&b, c1, c2), nir_fadd(&b, c3, c4)), 0.18f));
    nir_def *ta = nir_channel(&b, tint, 3);
    nir_def *inv_ta = nir_fsub(&b, nir_imm_float(&b, 1.0f), ta);
    nir_def *rgb = nir_fadd(&b, nir_fmul(&b, sum, inv_ta), nir_fmul(&b, tint, ta));
    nir_def *out = nir_vec4(&b, nir_channel(&b, rgb, 0), nir_channel(&b, rgb, 1),
                            nir_channel(&b, rgb, 2), nir_imm_float(&b, 1.0f));
    nir_store_var(&b, out_col, out, 0xf);
    return b.shader;
}

/* Helper: load u32 from arbitrary SSBO index at dynamic byte offset */
nir_def *ssbo_u32_idx(nir_builder *b, uint32_t ssbo_idx, nir_def *byte_off) {
    return nir_load_ssbo(b, 1, 32, nir_imm_int(b, (int)ssbo_idx), byte_off, .align_mul = 4, .align_offset = 0);
}

/* Linear-to-sRGB scalar transfer curve (matches Apple MTLPixelFormatRGBA16Float -> sRGB BGRA8) */
nir_def *linear_to_srgb_ch(nir_builder *b, nir_def *c) {
    nir_def *cl = nir_fmin(b, nir_fmax(b, c, nir_imm_float(b, 0.0f)), nir_imm_float(b, 1.0f));
    nir_def *lo = nir_fmul_imm(b, cl, 12.92f);
    nir_def *hi = nir_fsub(b, nir_fmul_imm(b, nir_fpow(b, nir_fmax(b, cl, nir_imm_float(b, 1e-6f)),
                                                       nir_imm_float(b, 1.0f / 2.4f)), 1.055f),
                           nir_imm_float(b, 0.055f));
    return nir_bcsel(b, nir_flt(b, cl, nir_imm_float(b, 0.0031308f)), lo, hi);
}

/* Fetch linear RGBA16Float (8 bytes/px) from SSBO 0 at clamped (ix, iy) -> linear vec4 */
nir_def *fetch_rgba16f_clamped(nir_builder *b, nir_def *ix, nir_def *iy,
                               nir_def *w_m1, nir_def *h_m1, nir_def *pitch_u64) {
    nir_def *cx = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, ix, w_m1));
    nir_def *cy = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, iy, h_m1));
    nir_def *idx = nir_iadd(b, nir_imul(b, cy, pitch_u64), cx);
    nir_def *off0 = nir_ishl_imm(b, idx, 3);
    nir_def *off1 = nir_iadd_imm(b, off0, 4);
    nir_def *rg = nir_unpack_half_2x16(b, ssbo_u32_idx(b, 0, off0));
    nir_def *ba = nir_unpack_half_2x16(b, ssbo_u32_idx(b, 0, off1));
    return nir_vec4(b, nir_channel(b, rg, 0), nir_channel(b, rg, 1),
                    nir_channel(b, ba, 0), nir_channel(b, ba, 1));
}

/* 2D Hardware Bilinear RGBA16Float + Linear->sRGB Compositor Fragment Shader
 * UBO 0 layout: u0=w(u32), u4=h(u32), u8=pitch_u64(u32 = pitch_bytes/8), u12=flags(u32) */
nir_shader *make_2d_tex_rgba16f_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_tex_rgba16f_fs");
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 1;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *tint = nir_load_var(&b, in_col);
    nir_def *w_u = ubo_u32(&b, 0);
    nir_def *h_u = ubo_u32(&b, 4);
    nir_def *pitch_u64 = ubo_u32(&b, 8);
    nir_def *w_m1 = nir_iadd_imm(&b, w_u, -1);
    nir_def *h_m1 = nir_iadd_imm(&b, h_u, -1);

    nir_def *fx = nir_fsub(&b, nir_fmul(&b, nir_channel(&b, uv, 0), nir_u2f32(&b, w_u)), nir_imm_float(&b, 0.5f));
    nir_def *fy = nir_fsub(&b, nir_fmul(&b, nir_channel(&b, uv, 1), nir_u2f32(&b, h_u)), nir_imm_float(&b, 0.5f));
    nir_def *flx = nir_ffloor(&b, fx);
    nir_def *fly = nir_ffloor(&b, fy);
    nir_def *tx = nir_fsub(&b, fx, flx);
    nir_def *ty = nir_fsub(&b, fy, fly);
    nir_def *x0 = nir_f2i32(&b, flx);
    nir_def *y0 = nir_f2i32(&b, fly);
    nir_def *x1 = nir_iadd_imm(&b, x0, 1);
    nir_def *y1 = nir_iadd_imm(&b, y0, 1);

    nir_def *c00 = fetch_rgba16f_clamped(&b, x0, y0, w_m1, h_m1, pitch_u64);
    nir_def *c10 = fetch_rgba16f_clamped(&b, x1, y0, w_m1, h_m1, pitch_u64);
    nir_def *c01 = fetch_rgba16f_clamped(&b, x0, y1, w_m1, h_m1, pitch_u64);
    nir_def *c11 = fetch_rgba16f_clamped(&b, x1, y1, w_m1, h_m1, pitch_u64);

    /* WindowServer RGBA16Float (pf=115) surfaces already carry sRGB-encoded halves (see f1eb6dc);
     * clamp directly to [0, 1] without applying a second linear->sRGB transfer curve. */
    nir_def *val = nir_flrp(&b, nir_flrp(&b, c00, c10, tx), nir_flrp(&b, c01, c11, tx), ty);
    nir_def *clamped = nir_fmin(&b, nir_fmax(&b, val, nir_imm_float(&b, 0.0f)), nir_imm_float(&b, 1.0f));
    nir_store_var(&b, out_col, nir_fmul(&b, clamped, tint), 0xf);
    return b.shader;
}

/* 2D Hardware 2-Plane RGB10A8_2P_XR10 (pf=550/551) & BGR10_XR (pf=554/555) Fragment Shader
 * SSBO 0 = Plane 0 (packed 10:10:10 XR: B[9:0], G[19:10], R[29:20])
 * SSBO 1 = Plane 1 (8-bit alpha, pitch1_bytes in UBO 0 offset 16)
 * UBO 0 layout: u0=w, u4=h, u8=pitch0_u32, u12=flags(bit0=hasPlane1Alpha), u16=pitch1_bytes */
nir_shader *make_2d_tex_xr10_2p_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_tex_xr10_2p_fs");
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 2;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *tint = nir_load_var(&b, in_col);
    nir_def *w_u = ubo_u32(&b, 0);
    nir_def *h_u = ubo_u32(&b, 4);
    nir_def *pitch0_u32 = ubo_u32(&b, 8);
    nir_def *flags = ubo_u32(&b, 12);
    nir_def *pitch1_bytes = ubo_u32(&b, 16);
    nir_def *w_m1 = nir_iadd_imm(&b, w_u, -1);
    nir_def *h_m1 = nir_iadd_imm(&b, h_u, -1);

    nir_def *ix = nir_imax(&b, nir_imm_int(&b, 0),
                           nir_imin(&b, nir_f2i32(&b, nir_fmul(&b, nir_channel(&b, uv, 0), nir_u2f32(&b, w_u))), w_m1));
    nir_def *iy = nir_imax(&b, nir_imm_int(&b, 0),
                           nir_imin(&b, nir_f2i32(&b, nir_fmul(&b, nir_channel(&b, uv, 1), nir_u2f32(&b, h_u))), h_m1));

    nir_def *off0 = nir_ishl_imm(&b, nir_iadd(&b, nir_imul(&b, iy, pitch0_u32), ix), 2);
    nir_def *p = ssbo_u32_idx(&b, 0, off0);

    auto xr10 = [&](nir_def *c10) {
        nir_def *f = nir_fmul_imm(&b, nir_fsub(&b, nir_u2f32(&b, c10), nir_imm_float(&b, 384.0f)), 1.0f / 510.0f);
        return nir_fmin(&b, nir_fmax(&b, f, nir_imm_float(&b, 0.0f)), nir_imm_float(&b, 1.0f));
    };
    nir_def *bl = xr10(nir_iand_imm(&b, p, 0x3ff));
    nir_def *gr = xr10(nir_iand_imm(&b, nir_ushr_imm(&b, p, 10), 0x3ff));
    nir_def *rd = xr10(nir_iand_imm(&b, nir_ushr_imm(&b, p, 20), 0x3ff));

    /* Plane 1 8-bit alpha via 32-bit aligned SSBO 1 load */
    nir_def *a_byte_off = nir_iadd(&b, nir_imul(&b, iy, pitch1_bytes), ix);
    nir_def *a_word = ssbo_u32_idx(&b, 1, nir_iand_imm(&b, a_byte_off, ~3));
    nir_def *a_shift = nir_ishl_imm(&b, nir_iand_imm(&b, a_byte_off, 3), 3);
    nir_def *a_u8 = nir_iand_imm(&b, nir_ushr(&b, a_word, a_shift), 0xff);
    nir_def *a_p1 = nir_fmul_imm(&b, nir_u2f32(&b, a_u8), 1.0f / 255.0f);

    nir_def *has_p1 = nir_ine_imm(&b, nir_iand_imm(&b, flags, 1), 0);
    nir_def *alpha = nir_bcsel(&b, has_p1, a_p1, nir_imm_float(&b, 1.0f));
    nir_def *is_zero_a = nir_feq(&b, alpha, nir_imm_float(&b, 0.0f));
    nir_def *rgba = nir_bcsel(&b, is_zero_a, nir_imm_vec4(&b, 0.0f, 0.0f, 0.0f, 0.0f),
                              nir_vec4(&b, rd, gr, bl, alpha));
    nir_store_var(&b, out_col, nir_fmul(&b, rgba, tint), 0xf);
    return b.shader;
}

/* Fetch 1-byte A8Unorm/R8Unorm glyph alpha from SSBO 0 at clamped (ix, iy) -> float in [0..1] */
nir_def *fetch_a8_clamped(nir_builder *b, nir_def *ix, nir_def *iy,
                          nir_def *w_m1, nir_def *h_m1, nir_def *pitch_bytes) {
    nir_def *cx = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, ix, w_m1));
    nir_def *cy = nir_imax(b, nir_imm_int(b, 0), nir_imin(b, iy, h_m1));
    nir_def *boff = nir_iadd(b, nir_imul(b, cy, pitch_bytes), cx);
    nir_def *word = ssbo_u32_idx(b, 0, nir_iand_imm(b, boff, ~3));
    nir_def *shift = nir_ishl_imm(b, nir_iand_imm(b, boff, 3), 3);
    nir_def *u8 = nir_iand_imm(b, nir_ushr(b, word, shift), 0xff);
    return nir_fmul_imm(b, nir_u2f32(b, u8), 1.0f / 255.0f);
}

/* 2D Hardware Bilinear A8Unorm/R8Unorm (pf=1/10/11) macOS Menu Bar & Text Glyph Fragment Shader
 * UBO 0 layout: u0=w(u32), u4=h(u32), u8=pitch_bytes(u32), u12=flags(u32) */
nir_shader *make_2d_tex_a8_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_tex_a8_fs");
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 1;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *tint = nir_load_var(&b, in_col);
    nir_def *w_u = ubo_u32(&b, 0);
    nir_def *h_u = ubo_u32(&b, 4);
    nir_def *pitch_bytes = ubo_u32(&b, 8);
    nir_def *w_m1 = nir_iadd_imm(&b, w_u, -1);
    nir_def *h_m1 = nir_iadd_imm(&b, h_u, -1);

    nir_def *fx = nir_fsub(&b, nir_fmul(&b, nir_channel(&b, uv, 0), nir_u2f32(&b, w_u)), nir_imm_float(&b, 0.5f));
    nir_def *fy = nir_fsub(&b, nir_fmul(&b, nir_channel(&b, uv, 1), nir_u2f32(&b, h_u)), nir_imm_float(&b, 0.5f));
    nir_def *flx = nir_ffloor(&b, fx);
    nir_def *fly = nir_ffloor(&b, fy);
    nir_def *tx = nir_fsub(&b, fx, flx);
    nir_def *ty = nir_fsub(&b, fy, fly);
    nir_def *x0 = nir_f2i32(&b, flx);
    nir_def *y0 = nir_f2i32(&b, fly);
    nir_def *x1 = nir_iadd_imm(&b, x0, 1);
    nir_def *y1 = nir_iadd_imm(&b, y0, 1);

    nir_def *a00 = fetch_a8_clamped(&b, x0, y0, w_m1, h_m1, pitch_bytes);
    nir_def *a10 = fetch_a8_clamped(&b, x1, y0, w_m1, h_m1, pitch_bytes);
    nir_def *a01 = fetch_a8_clamped(&b, x0, y1, w_m1, h_m1, pitch_bytes);
    nir_def *a11 = fetch_a8_clamped(&b, x1, y1, w_m1, h_m1, pitch_bytes);

    nir_def *a = nir_flrp(&b, nir_flrp(&b, a00, a10, tx), nir_flrp(&b, a01, a11, tx), ty);
    nir_def *rgba = nir_vec4(&b, a, a, a, a);
    nir_store_var(&b, out_col, nir_fmul(&b, rgba, tint), 0xf);
    return b.shader;
}

/* =========================================================================
 * 1b. Hardware 16-QPU Compute Shaders (CSD via Selector 5!)
 * ========================================================================= */
/* cs_saxpy_f32: SSBO0[i] = ubo.a * SSBO1[i] + SSBO2[i] (local_size = 64x1x1) */
nir_shader *make_cs_saxpy_f32() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, get_nir_opts(), "cs_saxpy_f32");
    b.shader->info.workgroup_size[0] = 64;
    b.shader->info.workgroup_size[1] = 1;
    b.shader->info.workgroup_size[2] = 1;
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 3;

    nir_def *gid = nir_channel(&b, nir_load_global_invocation_id(&b, 32), 0);
    nir_def *count = ubo_u32(&b, 0);
    nir_def *a = ubo_f32(&b, 4);

    nir_push_if(&b, nir_ult(&b, gid, count));
    {
        nir_def *off = nir_ishl_imm(&b, gid, 2);
        nir_def *x = ssbo_u32_idx(&b, 1, off);
        nir_def *y = ssbo_u32_idx(&b, 2, off);
        nir_def *res = nir_fadd(&b, nir_fmul(&b, a, x), y);
        nir_store_ssbo(&b, res, nir_imm_int(&b, 0), off, .write_mask = 1, .align_mul = 4, .align_offset = 0);
    }
    nir_pop_if(&b, nullptr);
    return b.shader;
}

/* cs_fill_u32: SSBO0[i] = ubo.val (local_size = 64x1x1) */
nir_shader *make_cs_fill_u32() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, get_nir_opts(), "cs_fill_u32");
    b.shader->info.workgroup_size[0] = 64;
    b.shader->info.workgroup_size[1] = 1;
    b.shader->info.workgroup_size[2] = 1;
    b.shader->info.num_ubos = 1;
    b.shader->info.num_ssbos = 1;

    nir_def *gid = nir_channel(&b, nir_load_global_invocation_id(&b, 32), 0);
    nir_def *count = ubo_u32(&b, 0);
    nir_def *val = ubo_u32(&b, 4);

    nir_push_if(&b, nir_ult(&b, gid, count));
    {
        nir_def *off = nir_ishl_imm(&b, gid, 2);
        nir_store_ssbo(&b, val, nir_imm_int(&b, 0), off, .write_mask = 1, .align_mul = 4, .align_offset = 0);
    }
    nir_pop_if(&b, nullptr);
    return b.shader;
}

/* =========================================================================
 * 2. 3D Hardware Lit & Textured Mesh Pipeline (Games / Metal 3D!)
 *    Vertex layout: loc0=pos(vec3), loc1=normal(vec3), loc2=color(vec4), loc3=uv(vec2)
 *    UBO 0 layout:
 *      0..63   : mvp[4]   (4 x vec4 column-major)
 *      64..127 : model[4] (4 x vec4 column-major)
 *      128..143: lightDir (xyz = norm light dir, w = ambient)
 *      144..159: camPos   (xyz = eye pos, w = specStrength)
 *      160..175: texInfo  (u32 w, u32 h, u32 pitch_u32, u32 flags)
 * ========================================================================= */
nir_def *mul_mat4_vec4(nir_builder *b, uint32_t ubo_base, nir_def *v) {
    nir_def *c0 = ubo_vec4(b, ubo_base + 0);
    nir_def *c1 = ubo_vec4(b, ubo_base + 16);
    nir_def *c2 = ubo_vec4(b, ubo_base + 32);
    nir_def *c3 = ubo_vec4(b, ubo_base + 48);
    nir_def *r = nir_fmul(b, c0, nir_channel(b, v, 0));
    r = nir_fadd(b, r, nir_fmul(b, c1, nir_channel(b, v, 1)));
    r = nir_fadd(b, r, nir_fmul(b, c2, nir_channel(b, v, 2)));
    r = nir_fadd(b, r, nir_fmul(b, c3, nir_channel(b, v, 3)));
    return r;
}

nir_shader *make_3d_vs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_VERTEX, get_nir_opts(), "p3d_vs");
    b.shader->info.num_ubos = 1;

    nir_variable *in_pos = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec_type(3), "in_pos");
    in_pos->data.location = VERT_ATTRIB_GENERIC0;
    in_pos->data.driver_location = 0;

    nir_variable *in_nrm = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec_type(3), "in_nrm");
    in_nrm->data.location = VERT_ATTRIB_GENERIC1;
    in_nrm->data.driver_location = 1;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "in_col");
    in_col->data.location = VERT_ATTRIB_GENERIC2;
    in_col->data.driver_location = 2;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec_type(2), "in_uv");
    in_uv->data.location = VERT_ATTRIB_GENERIC3;
    in_uv->data.driver_location = 3;

    nir_variable *out_pos = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "gl_Position");
    out_pos->data.location = VARYING_SLOT_POS;
    out_pos->data.driver_location = 0;

    nir_variable *out_nrm = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "v_nrm");
    out_nrm->data.location = VARYING_SLOT_VAR0;
    out_nrm->data.driver_location = 1;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "v_col");
    out_col->data.location = VARYING_SLOT_VAR1;
    out_col->data.driver_location = 2;

    nir_variable *out_uv = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "v_uv");
    out_uv->data.location = VARYING_SLOT_VAR2;
    out_uv->data.driver_location = 3;

    nir_def *p3 = nir_load_var(&b, in_pos);
    nir_def *n3 = nir_load_var(&b, in_nrm);
    nir_def *col = nir_load_var(&b, in_col);
    nir_def *uv2 = nir_load_var(&b, in_uv);

    nir_def *p4 = nir_vec4(&b, nir_channel(&b, p3, 0), nir_channel(&b, p3, 1),
                           nir_channel(&b, p3, 2), nir_imm_float(&b, 1.0f));
    nir_def *n4 = nir_vec4(&b, nir_channel(&b, n3, 0), nir_channel(&b, n3, 1),
                           nir_channel(&b, n3, 2), nir_imm_float(&b, 0.0f));

    nir_def *clip = mul_mat4_vec4(&b, 0, p4);
    nir_def *wnrm = mul_mat4_vec4(&b, 64, n4);
    nir_def *wpos = mul_mat4_vec4(&b, 64, p4);

    nir_store_var(&b, out_pos, clip, 0xf);
    nir_store_var(&b, out_nrm,
                  nir_vec4(&b, nir_channel(&b, wnrm, 0), nir_channel(&b, wnrm, 1),
                           nir_channel(&b, wnrm, 2), nir_channel(&b, wpos, 2)), 0xf);
    nir_store_var(&b, out_col, col, 0xf);
    nir_store_var(&b, out_uv,
                  nir_vec4(&b, nir_channel(&b, uv2, 0), nir_channel(&b, uv2, 1),
                           nir_channel(&b, wpos, 0), nir_channel(&b, wpos, 1)), 0xf);
    return b.shader;
}

/* Hardware TMU 2D texture sample via nir_texop_tex (single hardware TMU instruction!) */
nir_def *sample_tmu_2d(nir_builder *b, nir_def *u, nir_def *v, uint32_t tex_idx) {
    nir_tex_instr *tex = nir_tex_instr_create(b->shader, 1);
    tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
    tex->op = nir_texop_tex;
    tex->dest_type = nir_type_float32;
    tex->coord_components = 2;
    tex->texture_index = tex_idx;
    tex->sampler_index = tex_idx;
    tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_vec2(b, u, v));
    nir_def_init(&tex->instr, &tex->def, 4, 32);
    nir_builder_instr_insert(b, &tex->instr);
    return &tex->def;
}

/* 2D Hardware TMU UIF Textured Compositor Fragment Shader (single TMU bilinear/mip lookup!) */
nir_shader *make_2d_tmu_fs() {
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), "p2d_tmu_fs");
    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR0;
    in_uv->data.driver_location = 0;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *uv = nir_load_var(&b, in_uv);
    nir_def *tint = nir_load_var(&b, in_col);
    nir_def *tex = sample_tmu_2d(&b, nir_channel(&b, uv, 0), nir_channel(&b, uv, 1), 0u);
    nir_store_var(&b, out_col, nir_fmul(&b, tex, tint), 0xf);
    return b.shader;
}

/* 3D Blinn-Phong Per-Pixel Lit Fragment Shader (16-QPU VideoCore VII!)
 * tex_mode: 0 = untextured, 1 = linear SSBO BGRA8, 2 = Hardware TMU UIF Bilinear/Mipmapped */
nir_shader *make_3d_fs(int tex_mode) {
    const char *nm = (tex_mode == 2) ? "p3d_tmu_fs" : (tex_mode == 1 ? "p3d_tex_fs" : "p3d_lit_fs");
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, get_nir_opts(), nm);
    b.shader->info.num_ubos = 1;
    if (tex_mode == 1) b.shader->info.num_ssbos = 1;

    nir_variable *in_nrm = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_nrm");
    in_nrm->data.location = VARYING_SLOT_VAR0;
    in_nrm->data.driver_location = 0;
    in_nrm->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_col = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_col");
    in_col->data.location = VARYING_SLOT_VAR1;
    in_col->data.driver_location = 1;
    in_col->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *in_uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "v_uv");
    in_uv->data.location = VARYING_SLOT_VAR2;
    in_uv->data.driver_location = 2;
    in_uv->data.interpolation = INTERP_MODE_SMOOTH;

    nir_variable *out_col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "out_col");
    out_col->data.location = FRAG_RESULT_DATA0;
    out_col->data.driver_location = 0;

    nir_def *vn = nir_load_var(&b, in_nrm);
    nir_def *vc = nir_load_var(&b, in_col);
    nir_def *vu = nir_load_var(&b, in_uv);

    nir_def *n = nir_vec3(&b, nir_channel(&b, vn, 0), nir_channel(&b, vn, 1), nir_channel(&b, vn, 2));
    nir_def *nlen2 = nir_fmax(&b, nir_fdot3(&b, n, n), nir_imm_float(&b, 1e-6f));
    nir_def *nrm = nir_fmul(&b, n, nir_frsq(&b, nlen2));

    nir_def *ldir4 = ubo_vec4(&b, 128);
    nir_def *cam4  = ubo_vec4(&b, 144);
    nir_def *ldir  = nir_vec3(&b, nir_channel(&b, ldir4, 0), nir_channel(&b, ldir4, 1), nir_channel(&b, ldir4, 2));
    nir_def *amb   = nir_channel(&b, ldir4, 3);
    nir_def *specK = nir_channel(&b, cam4, 3);

    nir_def *ndotl = nir_fmax(&b, nir_fdot3(&b, nrm, ldir), nir_imm_float(&b, 0.0f));
    /* Halfway vector with fixed/camera view dir */
    nir_def *wpos = nir_vec3(&b, nir_channel(&b, vu, 2), nir_channel(&b, vu, 3), nir_channel(&b, vn, 3));
    nir_def *cpos = nir_vec3(&b, nir_channel(&b, cam4, 0), nir_channel(&b, cam4, 1), nir_channel(&b, cam4, 2));
    nir_def *vvec = nir_fsub(&b, cpos, wpos);
    nir_def *vdir = nir_fmul(&b, vvec, nir_frsq(&b, nir_fmax(&b, nir_fdot3(&b, vvec, vvec), nir_imm_float(&b, 1e-6f))));
    nir_def *hvec = nir_fadd(&b, ldir, vdir);
    nir_def *hdir = nir_fmul(&b, hvec, nir_frsq(&b, nir_fmax(&b, nir_fdot3(&b, hvec, hvec), nir_imm_float(&b, 1e-6f))));
    nir_def *ndoth = nir_fmax(&b, nir_fdot3(&b, nrm, hdir), nir_imm_float(&b, 0.0f));
    /* Blinn-Phong shininess = 32 via 5 squarings (zero pow() overhead!) */
    nir_def *s2  = nir_fmul(&b, ndoth, ndoth);
    nir_def *s4  = nir_fmul(&b, s2, s2);
    nir_def *s8  = nir_fmul(&b, s4, s4);
    nir_def *s16 = nir_fmul(&b, s8, s8);
    nir_def *s32 = nir_fmul(&b, s16, s16);
    nir_def *spec = nir_fmul(&b, s32, specK);

    nir_def *albedo = vc;
    if (tex_mode == 1) {
        nir_def *tw = ubo_u32(&b, 160);
        nir_def *th = ubo_u32(&b, 164);
        nir_def *tp = ubo_u32(&b, 168);
        nir_def *tex = sample_bgra8_bilinear(&b, nir_channel(&b, vu, 0), nir_channel(&b, vu, 1),
                                             nir_u2f32(&b, tw), nir_u2f32(&b, th),
                                             nir_iadd_imm(&b, tw, -1), nir_iadd_imm(&b, th, -1), tp);
        albedo = nir_fmul(&b, vc, tex);
    } else if (tex_mode == 2) {
        nir_def *tex = sample_tmu_2d(&b, nir_channel(&b, vu, 0), nir_channel(&b, vu, 1), 0u);
        albedo = nir_fmul(&b, vc, tex);
    }

    nir_def *lit = nir_fadd(&b, amb, nir_fmul_imm(&b, ndotl, 0.85f));
    nir_def *r = nir_fsat(&b, nir_fadd(&b, nir_fmul(&b, nir_channel(&b, albedo, 0), lit), spec));
    nir_def *g = nir_fsat(&b, nir_fadd(&b, nir_fmul(&b, nir_channel(&b, albedo, 1), lit), spec));
    nir_def *bl = nir_fsat(&b, nir_fadd(&b, nir_fmul(&b, nir_channel(&b, albedo, 2), lit), spec));
    nir_store_var(&b, out_col, nir_vec4(&b, r, g, bl, nir_channel(&b, albedo, 3)), 0xf);
    return b.shader;
}

void prep_nir(nir_shader *nir) {
    /* Fragment shaders expect nir_lower_io before v3d_compile; vertex shaders
     * run nir_lower_io_vars_to_scalar + nir_lower_io internally inside v3d_compile
     * so ntq_setup_vs_inputs() sees the original shader_in variables for vattr_sizes[]. */
    NIR_PASS(_, nir, nir_lower_vars_to_ssa);
    NIR_PASS(_, nir, nir_lower_system_values);
    if (nir->info.stage == MESA_SHADER_FRAGMENT) {
        NIR_PASS(_, nir, nir_lower_io, nir_var_shader_in | nir_var_shader_out,
                 type_size_vec4, static_cast<nir_lower_io_options>(0));
    }
    NIR_PASS(_, nir, nir_opt_copy_prop);
    NIR_PASS(_, nir, nir_opt_dce);
    nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
}

struct CompiledProg {
    std::string name;
    std::vector<uint64_t> qpu;
    std::vector<uint32_t> u_contents;
    std::vector<uint32_t> u_data;
    uint8_t threads = 4;
    bool single_seg = false;
    uint32_t vpm_in = 0, vpm_out = 0;
    uint8_t vattr_sizes[8] = {};
    uint8_t num_inputs = 0;
    bool writes_z = false, disable_ez = false, uses_center_w = false, lock_sb = false, impl_pl = false;
    uint32_t As = 1, Ve = 1;
};

void emit_prog_c(std::ostream &os, const CompiledProg &p) {
    os << "static const uint64_t kQpu_" << p.name << "[" << p.qpu.size() << "] = {\n";
    for (size_t i = 0; i < p.qpu.size(); ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%016llxULL", (unsigned long long)p.qpu[i]);
        os << ((i % 4 == 0) ? "    " : " ") << buf << ((i + 1 < p.qpu.size()) ? "," : "")
           << ((i % 4 == 3 || i + 1 == p.qpu.size()) ? "\n" : "");
    }
    os << "};\n";
    os << "static const uint32_t kUCont_" << p.name << "[" << (p.u_contents.empty() ? 1 : p.u_contents.size()) << "] = {";
    if (p.u_contents.empty()) os << "0";
    for (size_t i = 0; i < p.u_contents.size(); ++i) os << (i ? "," : "") << p.u_contents[i];
    os << "};\n";
    os << "static const uint32_t kUData_" << p.name << "[" << (p.u_data.empty() ? 1 : p.u_data.size()) << "] = {";
    if (p.u_data.empty()) os << "0";
    for (size_t i = 0; i < p.u_data.size(); ++i) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "0x%xu", p.u_data[i]);
        os << (i ? "," : "") << buf;
    }
    os << "};\n";
    os << "static const RavynV3dShaderBlob kSh_" << p.name << " = {\n"
       << "    kQpu_" << p.name << ", " << p.qpu.size() << "u,\n"
       << "    kUCont_" << p.name << ", kUData_" << p.name << ", " << p.u_contents.size() << "u,\n"
       << "    " << (int)p.threads << "u, " << (p.single_seg ? 1 : 0) << "u,\n"
       << "    " << p.vpm_in << "u, " << p.vpm_out << "u, " << p.As << "u, " << p.Ve << "u,\n"
       << "    " << (int)p.num_inputs << "u, "
       << (p.writes_z ? 1 : 0) << "u, " << (p.disable_ez ? 1 : 0) << "u, "
       << (p.uses_center_w ? 1 : 0) << "u, " << (p.lock_sb ? 1 : 0) << "u, " << (p.impl_pl ? 1 : 0) << "u,\n"
       << "    {" << (int)p.vattr_sizes[0] << "," << (int)p.vattr_sizes[1] << ","
                  << (int)p.vattr_sizes[2] << "," << (int)p.vattr_sizes[3] << "}\n"
       << "};\n\n";
}

} // namespace

int main(int argc, char **argv) {
    const char *out_path = (argc > 1) ? argv[1] : "/tmp/v3d71_shaders_gen.h";
    glsl_type_singleton_init_or_ref();

    v3d_device_info dev{};
    dev.ver = 71;
    dev.rev = 7;
    dev.compat_rev = 7;
    dev.qpu_count = 16;
    dev.vpm_size = 16384;
    dev.has_accumulators = false;
    dev.has_reset_counter = true;
    dev.clipper_xy_granularity = 64.0f;
    dev.cle_readahead = 1024;
    dev.page_size = 16384;
    dev.max_framebuffer_size = 4096;
    dev.max_render_targets = 4;

    const v3d_compiler *comp = v3d_compiler_init(&dev, 4);
    std::vector<CompiledProg> progs;

    auto compile_fs = [&](const char *name, nir_shader *nir, v3d_fs_prog_data **out_fsd) {
        prep_nir(nir);
        v3d_fs_key fk{};
        fk.logicop_func = PIPE_LOGICOP_COPY;
        fk.cbufs = 0x1u;
        fk.swap_color_rb = 0x1u; /* macOS BGRA8Unorm */
        v3d_prog_data *pd = nullptr;
        uint32_t sz = 0;
        uint64_t *code = v3d_compile(comp, &fk.base, &pd, nir, v3d_dbg, nullptr, 1, 0, &sz);
        ralloc_free(nir);
        if (!code || !pd) { std::fprintf(stderr, "FAIL FS %s\n", name); std::exit(1); }
        auto *fsd = reinterpret_cast<v3d_fs_prog_data *>(pd);
        CompiledProg cp;
        cp.name = name;
        cp.qpu.assign(code, code + sz / 8);
        cp.qpu.push_back(0ULL); /* V3D_QPU_PREFETCH_PAD */
        cp.threads = pd->threads;
        cp.single_seg = pd->single_seg;
        cp.num_inputs = fsd->num_inputs;
        cp.writes_z = fsd->writes_z;
        cp.disable_ez = fsd->disable_ez;
        cp.uses_center_w = fsd->uses_center_w;
        cp.lock_sb = fsd->lock_scoreboard_on_first_thrsw;
        cp.impl_pl = fsd->uses_implicit_point_line_varyings;
        for (uint32_t i = 0; i < pd->uniforms.count; ++i) {
            cp.u_contents.push_back((uint32_t)pd->uniforms.contents[i]);
            cp.u_data.push_back(pd->uniforms.data[i]);
        }
        std::printf("[FS] %-16s : %3u QPU insns, %ux thr, inputs=%u, unifs=%u, spills=%u\n",
                    name, sz / 8, pd->threads, fsd->num_inputs, pd->uniforms.count, pd->spill_size);
        for (uint32_t i = 0; i < sz / 8 && i < 16; ++i) {
            const char *dis = v3d_qpu_disasm(&dev, code[i]);
            std::printf("    %02u: %016llx  %s\n", i, (unsigned long long)code[i], dis ? dis : "?");
            if (dis) ralloc_free(const_cast<char *>(dis));
        }
        std::printf("    unifs:");
        for (uint32_t i = 0; i < pd->uniforms.count; ++i)
            std::printf(" [%u:c=%u,d=0x%x]", i, (unsigned)pd->uniforms.contents[i], pd->uniforms.data[i]);
        std::printf("\n");
        std::free(code);
        if (out_fsd) *out_fsd = fsd; else ralloc_free(pd);
        progs.push_back(cp);
    };

    auto compile_vs_pair = [&](const char *cs_name, const char *vs_name,
                               nir_shader *(*maker)(), const v3d_fs_prog_data *fsd) {
        nir_shader *n_cs = maker();
        nir_shader *n_vs = maker();
        prep_nir(n_cs);
        prep_nir(n_vs);

        v3d_vs_key ck{}, vk{};
        ck.base.is_last_geometry_stage = true;
        ck.is_coord = true;
        ck.num_used_outputs = 0;

        vk.base.is_last_geometry_stage = true;
        vk.is_coord = false;
        vk.num_used_outputs = fsd->num_inputs;
        for (uint32_t i = 0; i < fsd->num_inputs; ++i) {
            vk.used_outputs[i] = fsd->input_slots[i];
        }

        v3d_prog_data *cpd = nullptr, *vpd = nullptr;
        uint32_t csz = 0, vsz = 0;
        uint64_t *ccode = v3d_compile(comp, &ck.base, &cpd, n_cs, v3d_dbg, nullptr, 1, 0, &csz);
        uint64_t *vcode = v3d_compile(comp, &vk.base, &vpd, n_vs, v3d_dbg, nullptr, 2, 0, &vsz);
        ralloc_free(n_cs);
        ralloc_free(n_vs);
        if (!ccode || !vcode || !cpd || !vpd) {
            std::fprintf(stderr, "FAIL VS pair %s/%s\n", cs_name, vs_name);
            std::exit(1);
        }
        auto *cs_d = reinterpret_cast<v3d_vs_prog_data *>(cpd);
        auto *vs_d = reinterpret_cast<v3d_vs_prog_data *>(vpd);
        vpm_config vpm_bin{}, vpm_ren{};
        if (!v3d_compute_vpm_config(&dev, cs_d, vs_d, nullptr, nullptr, &vpm_bin, &vpm_ren)) {
            std::fprintf(stderr, "FAIL v3d_compute_vpm_config %s/%s\n", cs_name, vs_name);
            std::exit(1);
        }

        auto pack = [&](const char *nm, uint64_t *code, uint32_t sz,
                        v3d_vs_prog_data *vd, const vpm_config &vc) {
            CompiledProg cp;
            cp.name = nm;
            cp.qpu.assign(code, code + sz / 8);
            cp.qpu.push_back(0ULL);
            cp.threads = vd->base.threads;
            cp.single_seg = vd->base.single_seg;
            cp.vpm_in = vd->separate_segments ? vd->vpm_input_size : 0u;
            cp.vpm_out = vd->vpm_output_size;
            cp.As = vc.As;
            cp.Ve = vc.Ve;
            for (int i = 0; i < 4; ++i) cp.vattr_sizes[i] = vd->vattr_sizes[i];
            for (uint32_t i = 0; i < vd->base.uniforms.count; ++i) {
                cp.u_contents.push_back((uint32_t)vd->base.uniforms.contents[i]);
                cp.u_data.push_back(vd->base.uniforms.data[i]);
            }
            std::printf("[VS] %-16s : %3u QPU insns, %ux thr, vpm_in=%u vpm_out=%u As=%u Ve=%u attrs=(%u,%u,%u,%u) unifs=%u\n",
                        nm, sz / 8, cp.threads, cp.vpm_in, cp.vpm_out, cp.As, cp.Ve,
                        cp.vattr_sizes[0], cp.vattr_sizes[1], cp.vattr_sizes[2], cp.vattr_sizes[3],
                        (unsigned)cp.u_contents.size());
            progs.push_back(cp);
        };
        pack(cs_name, ccode, csz, cs_d, vpm_bin);
        pack(vs_name, vcode, vsz, vs_d, vpm_ren);
        std::free(ccode);
        std::free(vcode);
        ralloc_free(cpd);
        ralloc_free(vpd);
    };

    /* Compile 2D Pipelines */
    v3d_fs_prog_data *fs2d_solid = nullptr, *fs2d_bgra = nullptr, *fs2d_glass = nullptr;
    v3d_fs_prog_data *fs2d_r16f = nullptr, *fs2d_xr10 = nullptr, *fs2d_a8 = nullptr;
    compile_fs("p2d_solid_fs", make_2d_solid_fs(), &fs2d_solid);
    compile_vs_pair("p2d_solid_cs", "p2d_solid_vs", make_2d_vs, fs2d_solid);

    compile_fs("p2d_tex_bgra_fs", make_2d_tex_bgra_fs(), &fs2d_bgra);
    compile_vs_pair("p2d_tex_cs", "p2d_tex_vs", make_2d_vs, fs2d_bgra);

    compile_fs("p2d_glass_fs", make_2d_glass_fs(), &fs2d_glass);
    compile_vs_pair("p2d_glass_cs", "p2d_glass_vs", make_2d_vs, fs2d_glass);

    compile_fs("p2d_tex_rgba16f_fs", make_2d_tex_rgba16f_fs(), &fs2d_r16f);
    compile_vs_pair("p2d_r16f_cs", "p2d_r16f_vs", make_2d_vs, fs2d_r16f);

    compile_fs("p2d_tex_xr10_2p_fs", make_2d_tex_xr10_2p_fs(), &fs2d_xr10);
    compile_vs_pair("p2d_xr10_cs", "p2d_xr10_vs", make_2d_vs, fs2d_xr10);

    compile_fs("p2d_tex_a8_fs", make_2d_tex_a8_fs(), &fs2d_a8);
    compile_vs_pair("p2d_a8_cs", "p2d_a8_vs", make_2d_vs, fs2d_a8);

    /* Compile 2D TMU UIF & 3D Lit / Textured / TMU UIF Pipelines */
    v3d_fs_prog_data *fs2d_tmu = nullptr, *fs3d_lit = nullptr, *fs3d_tex = nullptr, *fs3d_tmu = nullptr;
    compile_fs("p2d_tmu_fs", make_2d_tmu_fs(), &fs2d_tmu);
    compile_vs_pair("p2d_tmu_cs", "p2d_tmu_vs", make_2d_vs, fs2d_tmu);

    compile_fs("p3d_lit_fs", make_3d_fs(0), &fs3d_lit);
    compile_vs_pair("p3d_lit_cs", "p3d_lit_vs", make_3d_vs, fs3d_lit);

    compile_fs("p3d_tex_fs", make_3d_fs(1), &fs3d_tex);
    compile_vs_pair("p3d_tex_cs", "p3d_tex_vs", make_3d_vs, fs3d_tex);

    compile_fs("p3d_tmu_fs", make_3d_fs(2), &fs3d_tmu);
    compile_vs_pair("p3d_tmu_cs", "p3d_tmu_vs", make_3d_vs, fs3d_tmu);

    /* Compile Hardware CSD Compute Pipelines */
    auto compile_cs = [&](const char *name, nir_shader *nir) {
        prep_nir(nir);
        v3d_key ck{};
        v3d_prog_data *pd = nullptr;
        uint32_t sz = 0;
        uint64_t *code = v3d_compile(comp, &ck, &pd, nir, v3d_dbg, nullptr, 1, 0, &sz);
        ralloc_free(nir);
        if (!code || !pd) { std::fprintf(stderr, "FAIL CS %s\n", name); std::exit(1); }
        CompiledProg cp;
        cp.name = name;
        cp.qpu.assign(code, code + sz / 8);
        cp.qpu.push_back(0ULL);
        cp.threads = pd->threads;
        cp.single_seg = pd->single_seg;
        for (uint32_t i = 0; i < pd->uniforms.count; ++i) {
            cp.u_contents.push_back((uint32_t)pd->uniforms.contents[i]);
            cp.u_data.push_back(pd->uniforms.data[i]);
        }
        std::printf("[CS] %-16s : %3u QPU insns, %ux thr, unifs=%u, spills=%u\n",
                    name, sz / 8, pd->threads, pd->uniforms.count, pd->spill_size);
        std::printf("    unifs:");
        for (uint32_t i = 0; i < pd->uniforms.count; ++i)
            std::printf(" [%u:c=%u,d=0x%x]", i, (unsigned)pd->uniforms.contents[i], pd->uniforms.data[i]);
        std::printf("\n");
        std::free(code);
        ralloc_free(pd);
        progs.push_back(cp);
    };
    compile_cs("cs_saxpy_f32", make_cs_saxpy_f32());
    compile_cs("cs_fill_u32", make_cs_fill_u32());

    ralloc_free(fs2d_solid);
    ralloc_free(fs2d_bgra);
    ralloc_free(fs2d_glass);
    ralloc_free(fs2d_r16f);
    ralloc_free(fs2d_xr10);
    ralloc_free(fs2d_a8);
    ralloc_free(fs2d_tmu);
    ralloc_free(fs3d_lit);
    ralloc_free(fs3d_tex);
    ralloc_free(fs3d_tmu);

    std::ofstream os(out_path);
    os << "/* AUTO-GENERATED by gen_v3d71_shaders.cpp via Mesa V3D 7.1.7 Compiler — DO NOT EDIT */\n"
       << "#pragma once\n#include <stdint.h>\n\n"
       << "typedef struct {\n"
       << "    const uint64_t *qpu;\n"
       << "    uint32_t qpu_count;\n"
       << "    const uint32_t *u_contents;\n"
       << "    const uint32_t *u_data;\n"
       << "    uint32_t u_count;\n"
       << "    uint8_t threads, single_seg;\n"
       << "    uint32_t vpm_in, vpm_out, As, Ve;\n"
       << "    uint8_t num_inputs, writes_z, disable_ez, uses_center_w, lock_sb, impl_pl;\n"
       << "    uint8_t vattr_sizes[4];\n"
       << "} RavynV3dShaderBlob;\n\n";
    /* Also emit the exact QUNIFORM enum constants used in our shaders! */
    os << "enum {\n"
       << "    RV_QUNIFORM_CONSTANT = " << (int)QUNIFORM_CONSTANT << ",\n"
       << "    RV_QUNIFORM_UNIFORM = " << (int)QUNIFORM_UNIFORM << ",\n"
       << "    RV_QUNIFORM_VIEWPORT_X_SCALE = " << (int)QUNIFORM_VIEWPORT_X_SCALE << ",\n"
       << "    RV_QUNIFORM_VIEWPORT_Y_SCALE = " << (int)QUNIFORM_VIEWPORT_Y_SCALE << ",\n"
       << "    RV_QUNIFORM_VIEWPORT_Z_OFFSET = " << (int)QUNIFORM_VIEWPORT_Z_OFFSET << ",\n"
       << "    RV_QUNIFORM_VIEWPORT_Z_SCALE = " << (int)QUNIFORM_VIEWPORT_Z_SCALE << ",\n"
       << "    RV_QUNIFORM_UBO_ADDR = " << (int)QUNIFORM_UBO_ADDR << ",\n"
       << "    RV_QUNIFORM_SSBO_OFFSET = " << (int)QUNIFORM_SSBO_OFFSET << ",\n"
       << "    RV_QUNIFORM_GET_SSBO_SIZE = " << (int)QUNIFORM_GET_SSBO_SIZE << ",\n"
       << "    RV_QUNIFORM_GET_UBO_SIZE = " << (int)QUNIFORM_GET_UBO_SIZE << ",\n"
       << "    RV_QUNIFORM_TMU_CONFIG_P0 = " << (int)QUNIFORM_TMU_CONFIG_P0 << ",\n"
       << "    RV_QUNIFORM_TMU_CONFIG_P1 = " << (int)QUNIFORM_TMU_CONFIG_P1 << ",\n"
       << "};\n\n";

    for (const auto &p : progs) emit_prog_c(os, p);
    os.close();
    std::printf("WROTE %s (%zu compiled V3D 7.1.7 QPU shader programs)!\n", out_path, progs.size());

    v3d_compiler_free(comp);
    glsl_type_singleton_decref();
    return 0;
}
