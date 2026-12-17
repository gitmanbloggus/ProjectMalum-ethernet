/* Raspberry Pi 5 HDMI as a native macOS display (IOMobileFramebufferLegacy subclass); see iomfb_pi5.hpp.
 *
 * Every hook below mirrors what AppleParavirtDisplay (macOS 27.2.1 vma2) does in the same slot, with the
 * paravirtual host replaced by a CPU copy into the VideoCore scanout buffer. Field offsets inside Apple's
 * objects come from that driver's code and are listed in one place (namespace off). */

#include "iomfb_pi5.hpp"
#include "vc_mailbox.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::display::iomfb {

namespace {

inline constexpr uint32_t kInstanceSize = 0x2000u; // IOMobileFramebufferLegacy itself is 0x1de0 bytes
inline constexpr uint32_t kFourccBGRA = 0x42475241u;
inline constexpr uint32_t kFourccRGhA = 0x52476841u;  // 'RGhA': 64-bit RGBA, IEEE half float per channel
inline constexpr uint32_t kSwapStateProgramming = 2u; // IOMFBSwapCompletionState while the swap is on screen

namespace off {
/* IOMobileFramebufferLegacy */
inline constexpr uint32_t kVblTime = 264;          // u64, last VBL absolute time (note_vbl_ISR)
inline constexpr uint32_t kCurrentSwap = 6720;     // IOMFBSwapIORequest* being programmed
inline constexpr uint32_t kQueueFirst = 6728;      // TAILQ of queued swaps: first element
inline constexpr uint32_t kQueueLast = 6736;       //   and address of the last element's next pointer
inline constexpr uint32_t kDisplayWidth = 0x1bf0;  // u32
inline constexpr uint32_t kDisplayHeight = 0x1bf4; // u32
inline constexpr uint32_t kPowerOff = 7180;        // u32, nonzero: client asked for display off
inline constexpr uint32_t kPowerRequested = 7184;  // u32, nonzero: a client power request is in effect
inline constexpr uint32_t kNotifyDeferred = 7642;  // u16, nonzero: hold swap-done notifications
inline constexpr uint32_t kHardwareUp = 140;       // u8, set once start_hardware has the display
inline constexpr uint32_t kPowerFields = 7180;     // 4 x u32 that start_hardware sets to 1 (7180..7192)
/* IOMFBSwapIORequest */
inline constexpr uint32_t kCursorX = 97;         // s32 (unaligned): cursor surface top-left on screen
inline constexpr uint32_t kCursorY = 101;        // s32 (unaligned)
inline constexpr uint32_t kSwapId = 912;         // u64
inline constexpr uint32_t kSwapInfo = 976;       // u32
inline constexpr uint32_t kLayerUpdates = 984;   // u8: bit0 layer 0 updated, bit1 cursor updated
inline constexpr uint32_t kSwapStatus = 1004;    // u32: 0 (or 8) = programmable, else drop
inline constexpr uint32_t kLayer0Surface = 2944; // IOSurface*
inline constexpr uint32_t kCursorSurface = 2952; // IOSurface*
inline constexpr uint32_t kLinkNext = 3384;      // TAILQ_ENTRY: next
inline constexpr uint32_t kLinkPrev = 3392;      //   and address of the previous element's next pointer
/* IOMFBNotifyRequest */
inline constexpr uint32_t kNotifyAsyncRef = 24; // OSAsyncReference64
inline constexpr uint32_t kNotifyMask = 120;    // u32 tag mask (bit31: split 64-bit values)
inline constexpr uint32_t kNotifyLastVbl = 128; // u64
} // namespace off

template <typename T> inline T &at(void *base, uint32_t offset) noexcept {
    return *reinterpret_cast<T *>(static_cast<uint8_t *>(base) + offset);
}

inline int32_t read_s32(const void *base, uint32_t offset) noexcept {
    const auto *p = static_cast<const uint8_t *>(base) + offset;
    return static_cast<int32_t>(static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                                (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24));
}

template <typename Ret, typename... Args> inline Ret vcall(void *obj, uint32_t slot, Args... args) noexcept {
    auto *vt = *reinterpret_cast<uint64_t **>(obj);
    using Fn = Ret (*)(void *, Args...);
    return reinterpret_cast<Fn>(vt[slot])(obj, args...);
}

inline uint32_t umin(uint32_t a, uint32_t b) noexcept {
    return a < b ? a : b;
}
inline uint32_t umax(uint32_t a, uint32_t b) noexcept {
    return a > b ? a : b;
}

inline void release(const void *obj) noexcept {
    if (obj) kpi_OSObject_release(static_cast<const OSObject *>(obj));
}
inline void retain(const void *obj) noexcept {
    if (obj) kpi_OSObject_retain(static_cast<const OSObject *>(obj));
}

/* ------------------------------------------------------------------ state */

CustomMetaClass g_meta{};
uint64_t *g_vptr = nullptr;
void *g_self = nullptr;
IOService *g_provider = nullptr;
Scanout g_out{};
uint8_t g_edid[128]{};
bool g_has_edid = false;
using StartFn = bool (*)(void *, IOService *);
StartFn g_legacy_start = nullptr;
bool g_powered = false; // AppleParavirtDisplay starts off too: the first power evaluation turns it on
uint32_t g_back = 0u;   // double buffering: frame index to draw next
bool g_blank_on_power_off = false;           // boot-arg malum_iomfb_blank=1
inline constexpr uint32_t kTimingId = 1000u; // the one timing element (AppleParavirtDisplay: 1000 + index)
inline constexpr uint32_t kColorId = 100u;   // the one colour element (id | 100)

struct SwapInfoBlob {
    uint32_t tag;
    uint32_t pad;
    uint64_t vbl_time;
    uint64_t zero0;
    uint64_t swap_id;
    uint64_t swap_info;
    uint64_t zero1;
};
static_assert(sizeof(SwapInfoBlob) == 48, "SwapInfoBlob layout");
inline constexpr uint32_t kBlobRing = 6u;
SwapInfoBlob g_blobs[kBlobRing]{};
uint32_t g_blob_head = 0u;
uint32_t g_blob_tail = 0u;

uint8_t *g_half_lut =
    nullptr; // half float -> 8-bit table, 64 KiB from IOMallocData (too big for the kext RW segment)

/* A surface's pixels mapped into the kernel. Entries hold a retain on the surface and the mapping. */
struct Mapped {
    IOSurface *surf;
    IOMemoryMap *map;
    const uint8_t *va;
    uint32_t width, height, stride, fourcc;
    uint64_t last_use;
};

template <uint32_t N> struct SurfaceCache {
    Mapped e[N];
    uint64_t tick;
    uint32_t rejects;

    const Mapped *get(IOSurface *s) noexcept {
        if (!s) return nullptr;
        ++tick;
        Mapped *slot = &e[0];
        for (auto &m : e) {
            if (m.surf == s) {
                m.last_use = tick;
                return &m;
            }
            if (!m.surf) {
                slot = &m;
            } else if (slot->surf && m.last_use < slot->last_use) {
                slot = &m;
            }
        }
        drop(*slot);
        const uint32_t w = kpi_IOSurface_getWidth(s);
        const uint32_t h = kpi_IOSurface_getHeight(s);
        const uint32_t stride = kpi_IOSurface_getBytesPerRow(s);
        const uint32_t bpe = kpi_IOSurface_getBytesPerElement(s);
        const uint32_t fourcc = kpi_IOSurface_getPixelFormat(s);
        IOMemoryDescriptor *md = kpi_IOSurface_getMemoryDescriptor(s);
        const uint64_t len = md ? kpi_IOMemoryDescriptor_getLength(md) : 0u;
        const bool half = (fourcc == kFourccRGhA && bpe == 8u && g_half_lut != nullptr);
        if (!md || (bpe != 4u && !half) || w == 0u || h == 0u || stride < w * bpe ||
            static_cast<uint64_t>(stride) * h > len) {
            if (rejects++ < 8u) {
                klog("[MALUM-IOMFB] surface %p rejected: %ux%u stride=%u bpe=%u fmt=0x%08x len=%llu\n", s, w,
                     h, stride, bpe, fourcc, static_cast<unsigned long long>(len));
            }
            return nullptr;
        }
        /* Copy-back cached: WindowServer's scanout surfaces are write-combined, and reading through an inherited
         * write-combined mapping is uncached (~400 ms for one 16 MB half-float frame). compose() invalidates the
         * rows it reads. */
        constexpr uint32_t kIOMapCopybackCache = 0x300u;
        IOMemoryMap *map = kpi_IOMemoryDescriptor_map(md, kIOMapCopybackCache);
        const uintptr_t va = map ? kpi_IOMemoryMap_getVirtualAddress(map) : 0u;
        if (!va) {
            release(map);
            if (rejects++ < 8u) klog("[MALUM-IOMFB] surface %p: map failed\n", s);
            return nullptr;
        }
        retain(s);
        *slot = Mapped{s, map, reinterpret_cast<const uint8_t *>(va), w, h, stride, fourcc, tick};
        return slot;
    }

    void drop(Mapped &m) noexcept {
        release(m.map);
        release(m.surf);
        m = Mapped{};
    }

    void flush() noexcept {
        for (auto &m : e)
            drop(m);
    }

    bool owns(const Mapped *m) const noexcept {
        const uintptr_t p = reinterpret_cast<uintptr_t>(m);
        const uintptr_t lo = reinterpret_cast<uintptr_t>(e);
        return p >= lo && p < lo + sizeof(e);
    }
};

SurfaceCache<4> g_frames{}; // WindowServer rotates a few full-screen surfaces through layer 0
SurfaceCache<2> g_cursors{};

/* Layer 0: the surface on screen (retained) and its mapping. */
IOSurface *g_l0_surf = nullptr;
const Mapped *g_l0 = nullptr;

struct Rect {
    uint32_t x0, y0, x1, y1; // half-open, screen pixels; empty when x0 >= x1 || y0 >= y1
    bool empty() const noexcept { return x0 >= x1 || y0 >= y1; }
};

/* Cursor plane: surface (retained), where its top-left sits on screen, and the visible part. */
struct Cursor {
    IOSurface *surf;
    const Mapped *m;
    int32_t x, y;
    bool visible;
    Rect screen;           // on-screen pixels it covers (clipped)
    uint32_t src_x, src_y; // surface pixel drawn at screen.x0/y0
};
Cursor g_cur{};
Rect g_cursor_drawn{}; // single buffer: where the cursor was last blended

/* Frame pacing */
uint64_t g_period_us = 16667u;
uint32_t g_period_ns = 16666667u;
uint64_t g_last_frame_us = 0u;
bool g_started = false;

/* Telemetry */
uint32_t g_swaps = 0u;
uint32_t g_cursor_logs = 0u;
uint64_t g_compose_us = 0u;
uint64_t g_window_start_us = 0u;
uint32_t g_window_swaps = 0u;
uint32_t g_window_full = 0u;
bool g_logged_fourcc = false;

/* ------------------------------------------------------------ drawing */

inline void dsb() noexcept {
    __asm__ volatile("dsb sy" ::: "memory");
}

inline void clean_nodsb(const void *p, size_t len) noexcept {
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~63ULL;
    const uintptr_t end = reinterpret_cast<uintptr_t>(p) + len;
    for (; a < end; a += 64u)
        __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
}

/* Copy pixels forcing alpha opaque. General registers only (the kernel is built -mgeneral-regs-only); 32 bytes
 * per iteration when both rows are 8-byte aligned, which full-screen rows always are. */
inline void copy_opaque(uint32_t *out, const uint32_t *in, uint32_t n) noexcept {
    constexpr uint64_t kAlpha2 = 0xff000000ff000000ULL;
    uint32_t x = 0u;
    if (((reinterpret_cast<uintptr_t>(out) | reinterpret_cast<uintptr_t>(in)) & 7u) == 0u) {
        auto *o = reinterpret_cast<uint64_t *>(out);
        const auto *i = reinterpret_cast<const uint64_t *>(in);
        const uint32_t n8 = n & ~7u;
        for (; x < n8; x += 8u) {
            const uint32_t q = x >> 1;
            const uint64_t a = i[q], b = i[q + 1u], c = i[q + 2u], d = i[q + 3u];
            o[q] = a | kAlpha2;
            o[q + 1u] = b | kAlpha2;
            o[q + 2u] = c | kAlpha2;
            o[q + 3u] = d | kAlpha2;
        }
    }
    for (; x < n; ++x)
        out[x] = in[x] | 0xff000000u;
}

/* Volatile so the compiler cannot merge neighbouring pixels into 8-byte stores at 4-byte-aligned addresses. */
inline void fill_black(uint32_t *out, uint32_t n) noexcept {
    volatile uint32_t *o = out;
    for (uint32_t x = 0u; x < n; ++x)
        o[x] = 0xff000000u;
}

/* Half float (one channel of 'RGhA') to an 8-bit channel value, through a 64K-entry table indexed by the raw bits.
 * Built with integer math (no FP in the kernel): clamp to [0, 1], scale to 255, and when WindowServer's values are
 * linear, apply the sRGB transfer function using the 4096-entry encode table below. */
bool g_half_linear = false; // boot-arg malum_iomfb_linear=1

/* sRGB OETF for linear values i/4095, scaled to 0..255 (integer, generated offline). */
#include "iomfb_srgb_lut.inc"

/* Value of a non-negative finite half in units of 1/2^24 (exact: halves are m * 2^(e-25) with 11-bit m). */
inline uint64_t half_to_fixed24(uint32_t h) noexcept {
    const uint32_t e = (h >> 10) & 0x1fu;
    const uint32_t m = h & 0x3ffu;
    if (e == 0u) return m;                               // subnormal: m * 2^-24
    return static_cast<uint64_t>(1024u + m) << (e - 1u); // (1024+m) * 2^(e-25) * 2^24
}

void build_half_lut() noexcept {
    if (!g_half_lut) g_half_lut = static_cast<uint8_t *>(kpi_IOMallocData(65536u));
    if (!g_half_lut) return;
    for (uint32_t h = 0u; h < 65536u; ++h) {
        uint32_t v;
        if (h & 0x8000u) {
            v = 0u; // negative (and -0): clamp to black
        } else if (((h >> 10) & 0x1fu) == 0x1fu) {
            v = (h & 0x3ffu) ? 0u : 255u; // NaN -> 0, +inf -> 255
        } else {
            const uint64_t f = half_to_fixed24(h); // value * 2^24
            if (f >= (1ULL << 24)) {
                v = 255u;
            } else if (g_half_linear) {
                v = kSrgbEncode[(f * 4095u + (1u << 23)) >> 24];
            } else {
                v = static_cast<uint32_t>((f * 255u + (1u << 23)) >> 24);
            }
        }
        g_half_lut[h] = static_cast<uint8_t>(v);
    }
}

/* One row of 'RGhA' (R in bits 0-15, G 16-31, B 32-47) to opaque BGRA8888. */
inline void convert_half_row(uint32_t *out, const uint64_t *in, uint32_t n) noexcept {
    const uint8_t *lut = g_half_lut;
    for (uint32_t x = 0u; x < n; ++x) {
        const uint64_t p = in[x];
        out[x] = 0xff000000u | (static_cast<uint32_t>(lut[p & 0xffffu]) << 16) |
                 (static_cast<uint32_t>(lut[(p >> 16) & 0xffffu]) << 8) | lut[(p >> 32) & 0xffffu];
    }
}

/* t / 255 for t in [0, 255*255], exact. */
inline uint32_t div255(uint32_t t) noexcept {
    return (t + 128u + ((t + 128u) >> 8)) >> 8;
}

/* Source-over with a premultiplied source (how WindowServer renders cursor glyphs). */
inline uint32_t blend_premul(uint32_t src, uint32_t dst) noexcept {
    const uint32_t a = src >> 24;
    if (a == 0xffu) return src;
    if (a == 0u && (src & 0x00ffffffu) == 0u) return dst;
    const uint32_t inv = 255u - a;
    uint32_t out = 0xff000000u;
    for (uint32_t sh = 0u; sh < 24u; sh += 8u) {
        const uint32_t c = ((src >> sh) & 0xffu) + div255(((dst >> sh) & 0xffu) * inv);
        out |= (c > 255u ? 255u : c) << sh;
    }
    return out;
}

/* Recompose screen rows [r.y0, r.y1), columns [r.x0, r.x1): layer 0, then the cursor, then push the lines out
 * of the CPU cache in bands so the scanout engine reads finished pixels ahead of the beam. */
void compose(uint8_t *fb, const Rect &r) noexcept {
    if (r.empty()) return;
    const uint32_t stride = g_out.stride;
    const uint32_t n = r.x1 - r.x0;
    const Mapped *l0 = g_l0;
    /* A copy, not a reference: every band must see the same cursor (callers hold g_out.lock, which is also
     * held while program_swap updates g_cur and the surface caches, so the mapping stays valid). */
    const Cursor c = g_cur;
    bool cur_on = c.visible && c.m && !c.screen.empty();
    if (cur_on) {
        bool ok = g_cursors.owns(c.m) && c.m->va && c.screen.x1 <= g_out.width && c.screen.y1 <= g_out.height;
        if (ok) {
            const uint64_t sw = c.screen.x1 - c.screen.x0;
            const uint64_t sh = c.screen.y1 - c.screen.y0;
            ok = static_cast<uint64_t>(c.src_x) + sw <= c.m->width &&
                 static_cast<uint64_t>(c.src_y) + sh <= c.m->height;
        }
        if (!ok) {
            static uint32_t bad = 0u;
            if (bad++ < 8u) {
                if (g_cursors.owns(c.m))
                    klog("[MALUM-IOMFB] bad cursor: screen=%u,%u-%u,%u src=%u,%u m=%ux%u stride=%u "
                         "va=%p cur=%d,%d\n",
                         c.screen.x0, c.screen.y0, c.screen.x1, c.screen.y1, c.src_x, c.src_y, c.m->width,
                         c.m->height, c.m->stride, c.m->va, c.x, c.y);
                else
                    klog("[MALUM-IOMFB] bad cursor: m=%p screen=%u,%u-%u,%u src=%u,%u cur=%d,%d\n",
                         static_cast<const void *>(c.m), c.screen.x0, c.screen.y0, c.screen.x1, c.screen.y1,
                         c.src_x, c.src_y, c.x, c.y);
            }
            cur_on = false;
        }
    }
    constexpr uint32_t kBand = 16u;
    for (uint32_t y0 = r.y0; y0 < r.y1; y0 += kBand) {
        const uint32_t y1 = umin(r.y1, y0 + kBand);
        /* Our mapping of the surface is cacheable while WindowServer (and the GPU) write it through their own
         * mappings: drop any stale lines of this band before reading it. */
        bool need_dsb = false;
        if (l0 && y0 < l0->height) {
            const uint32_t ly1 = umin(y1, l0->height);
            clean_nodsb(l0->va + static_cast<size_t>(y0) * l0->stride,
                        static_cast<size_t>(ly1 - y0) * l0->stride);
            need_dsb = true;
        }
        if (cur_on && y0 < c.screen.y1 && y1 > c.screen.y0) {
            const uint32_t cy0 = umax(y0, c.screen.y0);
            const uint32_t cy1 = umin(y1, c.screen.y1);
            clean_nodsb(c.m->va + static_cast<size_t>(c.src_y + (cy0 - c.screen.y0)) * c.m->stride,
                        static_cast<size_t>(cy1 - cy0) * c.m->stride);
            need_dsb = true;
        }
        if (need_dsb) dsb();
        for (uint32_t y = y0; y < y1; ++y) {
            auto *row = reinterpret_cast<uint32_t *>(fb + static_cast<size_t>(y) * stride);
            uint32_t *out = row + r.x0;
            if (l0 && y < l0->height) {
                const uint8_t *src_row = l0->va + static_cast<size_t>(y) * l0->stride;
                const uint32_t have = (r.x0 < l0->width) ? umin(n, l0->width - r.x0) : 0u;
                if (l0->fourcc == kFourccRGhA) {
                    convert_half_row(out, reinterpret_cast<const uint64_t *>(src_row) + r.x0, have);
                } else {
                    copy_opaque(out, reinterpret_cast<const uint32_t *>(src_row) + r.x0, have);
                }
                if (have < n) fill_black(out + have, n - have);
            } else {
                fill_black(out, n);
            }
            if (cur_on && y >= c.screen.y0 && y < c.screen.y1) {
                const uint32_t a = umax(r.x0, c.screen.x0);
                const uint32_t b = umin(r.x1, c.screen.x1);
                if (a < b) {
                    const auto *src =
                        reinterpret_cast<const uint32_t *>(
                            c.m->va + static_cast<size_t>(c.src_y + (y - c.screen.y0)) * c.m->stride) +
                        c.src_x + (a - c.screen.x0);
                    for (uint32_t x = a; x < b; ++x)
                        row[x] = blend_premul(src[x - a], row[x]);
                }
            }
        }
        dsb(); // the scanout buffer is write-combined: drain the band's stores ahead of the beam
    }
}

/* Log how WindowServer tagged a surface's colour: its IOSurfaceColorSpace value (name or ICC profile) and the
 * raw bulk colour attachments (transfer function / primaries enums, private layout). */
void log_surface_color(const IOSurface *s) noexcept {
    static const char *const keys[] = {"IOSurfaceColorSpace", "IOSurfaceICCProfile",
                                       "IOSurfaceTransferFunction", "IOSurfaceColorPrimaries",
                                       "IOSurfaceContentHeadroom"};
    for (const char *key : keys) {
        uint32_t err = 0u;
        OSObject *v = kpi_IOSurface_copyValue(s, key, &err);
        if (!v) continue;
        const OSMetaClass *meta =
            vcall<const OSMetaClass *>(const_cast<OSObject *>(v), kpi::kSlotGetMetaClass);
        const char *cls = meta ? kpi_OSMetaClass_getClassName(meta) : "?";
        if (cls && cls[0] == 'O' && cls[1] == 'S' && cls[2] == 'S' &&
            (cls[3] == 't' || cls[3] == 'y')) { // OSString / OSSymbol
            klog("[MALUM-IOMFB] layer 0 %s = \"%s\"\n", key, kpi_OSString_getCStringNoCopy(v));
        } else if (cls && cls[0] == 'O' && cls[1] == 'S' && cls[2] == 'D' && cls[3] == 'a') { // OSData
            const auto *b = static_cast<const uint8_t *>(kpi_OSData_getBytesNoCopy(v));
            const uint32_t n = kpi_OSData_getLength(v);
            /* ICC profiles carry their description as text: show any printable run that names the space. */
            char desc[49] = {};
            uint32_t dn = 0u;
            for (uint32_t i = 0u; b && i < n && dn < 48u; ++i) {
                const uint8_t ch = b[i];
                if (ch >= 0x20u && ch < 0x7fu) {
                    desc[dn++] = static_cast<char>(ch);
                } else if (dn < 6u) {
                    dn = 0u; // too short to be a name: keep looking
                } else if (i > 128u) {
                    break;
                }
            }
            desc[dn] = '\0';
            klog("[MALUM-IOMFB] layer 0 %s = %s, %u bytes, text '%s'\n", key, cls, n, desc);
        } else {
            klog("[MALUM-IOMFB] layer 0 %s = %s\n", key, cls ? cls : "?");
        }
        release(v);
    }
    uint8_t bulk[256] = {};
    unsigned long size = sizeof(bulk);
    const int32_t rc = kpi_IOSurface_getBulkAttachments(s, bulk, &size);
    klog("[MALUM-IOMFB] layer 0 bulk attachments rc=0x%x size=%lu:", static_cast<uint32_t>(rc), size);
    for (unsigned long i = 0u; i < size && i < 64u; ++i)
        klog(" %02x", bulk[i]);
    klog("\n");
}

void set_layer0(IOSurface *s) noexcept {
    if (s != g_l0_surf) {
        retain(s);
        release(g_l0_surf);
        g_l0_surf = s;
    }
    g_l0 = g_frames.get(s);
    if (g_l0 && !g_logged_fourcc) {
        g_logged_fourcc = true;
        const uint32_t f = g_l0->fourcc;
        klog("[MALUM-IOMFB] layer 0: %ux%u stride=%u format '%c%c%c%c'%s\n", g_l0->width, g_l0->height,
             g_l0->stride, static_cast<char>(f >> 24), static_cast<char>(f >> 16), static_cast<char>(f >> 8),
             static_cast<char>(f),
             f == kFourccRGhA   ? (g_half_linear ? " (half float, linear -> sRGB)" : " (half float)")
             : f == kFourccBGRA ? ""
                                : " (not BGRA: copied as 32-bit BGRA anyway)");
        log_surface_color(s);
    }
    /* A few raw pixels every 1200 swaps (about 20 s at 60 Hz), 24 times: lets the transfer function be checked
     * against a screencapture taken at about the same moment. */
    static uint32_t sampled = 0u, next_sample = 600u;
    if (g_l0 && g_half_lut && g_l0->fourcc == kFourccRGhA && sampled < 24u && g_swaps >= next_sample) {
        ++sampled;
        if (sampled == 2u) log_surface_color(g_l0_surf); // the desktop surface, not the boot screen
        next_sample = g_swaps + 1200u;
        static const uint32_t pts[][2] = {
            {10u, 5u}, {960u, 540u}, {300u, 700u}, {1600u, 300u}, {100u, 1000u}};
        for (const auto &pt : pts) {
            if (pt[0] >= g_l0->width || pt[1] >= g_l0->height) continue;
            const uint64_t *px =
                reinterpret_cast<const uint64_t *>(g_l0->va + static_cast<size_t>(pt[1]) * g_l0->stride) +
                pt[0];
            clean_nodsb(px, 8u);
            dsb();
            const uint64_t p = *px;
            const uint32_t r = p & 0xffffu, g = (p >> 16) & 0xffffu, b = (p >> 32) & 0xffffu;
            klog("[MALUM-IOMFB] sample %u,%u half r=%04x g=%04x b=%04x -> %u %u %u\n", pt[0], pt[1], r, g, b,
                 g_half_lut[r], g_half_lut[g], g_half_lut[b]);
        }
    }
}

void set_cursor(IOSurface *s, int32_t x, int32_t y) noexcept {
    if (s != g_cur.surf) {
        retain(s);
        release(g_cur.surf);
        g_cur.surf = s;
    }
    g_cur.x = x;
    g_cur.y = y;
    g_cur.visible = (s != nullptr);
    g_cur.m = s ? g_cursors.get(s) : nullptr;
    if (g_cur.m && g_cur.m->fourcc == kFourccRGhA) g_cur.m = nullptr; // the cursor blend handles BGRA only
    g_cur.screen = Rect{};
    if (!g_cur.m) return;
    clean_nodsb(g_cur.m->va, static_cast<size_t>(g_cur.m->stride) * g_cur.m->height); // fresh glyph pixels
    dsb();

    /* The glyph's area and hotspot within the surface; the rest of the surface is not part of the image. */
    const IOSurfaceImageExtents ext = kpi_IOSurface_getImageOriginAndExtents(s);
    uint32_t ox = ext.origin_x, oy = ext.origin_y, w = ext.width, h = ext.height;
    if (w == 0u || h == 0u || ox >= g_cur.m->width || oy >= g_cur.m->height) {
        ox = oy = 0u;
        w = g_cur.m->width;
        h = g_cur.m->height;
    }
    w = umin(w, g_cur.m->width - ox);
    h = umin(h, g_cur.m->height - oy);

    const int64_t sx0 = static_cast<int64_t>(x) + ox, sy0 = static_cast<int64_t>(y) + oy;
    const int64_t sx1 = sx0 + w, sy1 = sy0 + h;
    const int64_t cx0 = sx0 < 0 ? 0 : sx0, cy0 = sy0 < 0 ? 0 : sy0;
    const int64_t cx1 = sx1 > g_out.width ? g_out.width : sx1;
    const int64_t cy1 = sy1 > g_out.height ? g_out.height : sy1;
    if (cx0 >= cx1 || cy0 >= cy1) return;
    const int64_t src_x = static_cast<int64_t>(ox) + (cx0 - sx0);
    const int64_t src_y = static_cast<int64_t>(oy) + (cy0 - sy0);
    if (src_x < 0 || src_y < 0 || static_cast<uint64_t>(src_x) + (cx1 - cx0) > g_cur.m->width ||
        static_cast<uint64_t>(src_y) + (cy1 - cy0) > g_cur.m->height) {
        static uint32_t bad = 0u;
        if (bad++ < 8u)
            klog("[MALUM-IOMFB] cursor clip failed: x=%d y=%d ext=%u,%u %ux%u m=%ux%u screen="
                 "%lld,%lld-%lld,%lld src=%lld,%lld\n",
                 x, y, ox, oy, w, h, g_cur.m->width, g_cur.m->height, static_cast<long long>(cx0),
                 static_cast<long long>(cy0), static_cast<long long>(cx1), static_cast<long long>(cy1),
                 static_cast<long long>(src_x), static_cast<long long>(src_y));
        g_cur.screen = Rect{};
        return;
    }
    g_cur.screen = Rect{static_cast<uint32_t>(cx0), static_cast<uint32_t>(cy0), static_cast<uint32_t>(cx1),
                        static_cast<uint32_t>(cy1)};
    g_cur.src_x = static_cast<uint32_t>(src_x);
    g_cur.src_y = static_cast<uint32_t>(src_y);
    if (g_cursor_logs < 6u) {
        ++g_cursor_logs;
        klog("[MALUM-IOMFB] cursor %ux%u fmt=0x%08x area=%u,%u %ux%u hotspot=%u,%u at %d,%d\n",
             g_cur.m->width, g_cur.m->height, g_cur.m->fourcc, ext.origin_x, ext.origin_y, ext.width,
             ext.height, ext.hotspot_x, ext.hotspot_y, x, y);
    }
}

/* Pace frames by the display period with a sleeping wait. The firmware mailbox wait-for-vsync
 * request is answered at vblank, but polling it (or the udelay tail of clock pacing) kept the
 * IOMFB swap path busy on the caller's thread for a whole frame per swap. Round the remaining
 * wait up to the next millisecond so the thread sleeps instead of spinning. */
void wait_frame() noexcept {
    const uint64_t now = now_usec();
    const uint64_t next = g_last_frame_us + g_period_us;
    if (g_last_frame_us != 0u && now < next) {
        const uint64_t wait = next - now;
        kpi_IOSleep(static_cast<unsigned int>((wait + 999u) / 1000u));
        g_last_frame_us = next;
    } else {
        g_last_frame_us = now;
    }
}

/* Put the current swap request on screen. Runs on the framebuffer's work loop with its command gate held. */
void program_swap(void *self, void *req) noexcept {
    (void)self;
    const uint8_t updates = at<uint8_t>(req, off::kLayerUpdates);
    bool full = false;
    bool cursor = false;
    /* Layer 0 / cursor state and the surface caches (whose slots get() may evict) change only under the lock
     * compose() runs under: a cursor update racing a compose left it reading a cleared g_cur.m. */
    if (g_out.lock) kpi_IOLockLock(g_out.lock);
    if (updates & 1u) {
        if (IOSurface *s = at<IOSurface *>(req, off::kLayer0Surface)) {
            set_layer0(s);
            full = true;
        }
    }
    if (updates & 2u) {
        set_cursor(at<IOSurface *>(req, off::kCursorSurface), read_s32(req, off::kCursorX),
                   read_s32(req, off::kCursorY));
        cursor = true;
    }

    if (g_swaps < 8u) {
        klog("[MALUM-IOMFB] swap #%u updates=0x%x layer0=%p cursor=%p @%d,%d powered=%u\n", g_swaps, updates,
             at<IOSurface *>(req, off::kLayer0Surface), at<IOSurface *>(req, off::kCursorSurface),
             read_s32(req, off::kCursorX), read_s32(req, off::kCursorY), g_powered ? 1u : 0u);
    }
    ++g_swaps;

    const uint64_t t0 = now_usec();
    if (!g_out.double_buffered) wait_frame();
    const uint64_t t1 = now_usec();
    /* Drawn whatever the power state: AppleParavirtDisplay also programs every swap, and a power-off only
     * blanks the HDMI output. */
    if (g_out.pixels && (full || cursor)) {
        if (g_out.double_buffered) {
            uint8_t *fb = g_out.pixels + static_cast<size_t>(g_back) * g_out.frame_bytes;
            compose(fb, Rect{0u, 0u, g_out.width, g_out.height});
            wait_frame();
            if (g_out.flip) g_out.flip(g_back);
            g_back ^= 1u;
            ++g_window_full;
        } else if (full) {
            compose(g_out.pixels, Rect{0u, 0u, g_out.width, g_out.height});
            ++g_window_full;
        } else {
            /* Cursor only: repaint where it was and where it is now. */
            const Rect &a = g_cursor_drawn;
            const Rect &b = g_cur.screen;
            Rect u = a.empty() ? b
                     : b.empty()
                         ? a
                         : Rect{umin(a.x0, b.x0), umin(a.y0, b.y0), umax(a.x1, b.x1), umax(a.y1, b.y1)};
            compose(g_out.pixels, u);
        }
        g_cursor_drawn = g_cur.visible ? g_cur.screen : Rect{};
    }
    const uint64_t t2 = now_usec();
    if (g_out.lock) kpi_IOLockUnlock(g_out.lock);

    g_compose_us += t2 - t1;
    ++g_window_swaps;
    if (g_window_start_us == 0u) g_window_start_us = t0;
    if (t2 - g_window_start_us >= 10000000u) {
        const uint64_t span = t2 - g_window_start_us;
        klog("[MALUM-IOMFB] %u swaps in %llu ms (%u full frames), compose avg %llu us, paced=clock\n",
             g_window_swaps, static_cast<unsigned long long>(span / 1000u), g_window_full,
             static_cast<unsigned long long>(g_compose_us / (g_window_swaps ? g_window_swaps : 1u)));
        g_window_start_us = t2;
        g_window_swaps = 0u;
        g_window_full = 0u;
        g_compose_us = 0u;
    }
}

/* -------------------------------------------- IOMobileFramebufferLegacy hooks */

const OSMetaClass *mfb_getMetaClass(const void *) noexcept {
    return g_meta.as_meta();
}
void dtor_noop(void *) noexcept {}
uint32_t mfb_display_width(const void *) noexcept {
    return g_out.width;
}
uint32_t mfb_display_height(const void *) noexcept {
    return g_out.height;
}
void mfb_get_display_size(const void *, uint32_t *w, uint32_t *h) noexcept {
    if (w) *w = g_out.width;
    if (h) *h = g_out.height;
}

/* AppleParavirtDisplay::start_hardware, once its host link is up: the base class's power/online words and its
 * hardware-ready flag. */
bool mfb_start_hardware(void *self) noexcept {
    for (uint32_t i = 0u; i < 4u; ++i)
        at<uint32_t>(self, off::kPowerFields + 4u * i) = 1u;
    at<uint8_t>(self, off::kHardwareUp) = 1u;
    return true;
}

/* WindowServer (and start, below) select the output mode by element IDs, colour first: AppleParavirtDisplay matches
 * the timing element against the second argument and the colour element against the first. Only our one
 * timing/colour pair exists. */
IOReturn mfb_set_digital_out_mode(void *self, uint32_t color_id, uint32_t timing_id) noexcept {
    klog("[MALUM-IOMFB] set_digital_out_mode(color %u, timing %u)\n", color_id, timing_id);
    if (timing_id != kTimingId || color_id != kColorId) return kIOReturnUnsupported;
    at<uint32_t>(self, off::kDisplayWidth) = g_out.width;
    at<uint32_t>(self, off::kDisplayHeight) = g_out.height;
    kpi_IORegistryEntry_setPropU64(self, "DisplayWidth", g_out.width, 32u);
    kpi_IORegistryEntry_setPropU64(self, "DisplayHeight", g_out.height, 32u);
    kpi_IORegistryEntry_setPropU64(self, "DPTimingModeId", timing_id, 64u);
    return kIOReturnSuccess; // the base class's version is a stub that returns kIOReturnUnsupported
}
IOReturn mfb_stop_hardware_gated(void *) noexcept {
    return kIOReturnSuccess;
}
bool mfb_verify_swap(void *, void *) noexcept {
    return true;
}
bool mfb_are_timings_enabled(const void *) noexcept {
    return false;
}
IOReturn mfb_unsupported(void *) noexcept {
    return kIOReturnUnsupported;
}
IOReturn mfb_success(void *) noexcept {
    return kIOReturnSuccess;
}
void mfb_nothing(void *) noexcept {}
IOReturn mfb_get_protection_options(void *, uint64_t *opts) noexcept {
    if (opts) *opts = 0u;
    return kIOReturnSuccess;
}

IOReturn mfb_set_notify_tag_mask_gated(void *, uint32_t type, void *notify_req, uint32_t mask) noexcept {
    if (type != 3u) return kIOReturnBadArgument;
    at<uint32_t>(notify_req, off::kNotifyMask) = mask;
    return kIOReturnSuccess;
}

/* Pack the swap-done record into the client's async notification, in the tag-mask order IOMobileFramebuffer
 * clients decode (AppleParavirtDisplay::do_swap_info_notify_gated). */
IOReturn mfb_do_swap_info_notify_gated(void *, void *notify_req, const SwapInfoBlob *blob) noexcept {
    uint64_t args[16]{};
    const uint32_t mask0 = at<uint32_t>(notify_req, off::kNotifyMask);
    args[0] = mask0;
    args[1] = blob->tag;
    uint32_t n = 2u;
    const uint64_t *vals = &blob->vbl_time;
    for (uint32_t i = 0u; i < 5u; ++i) {
        if (!((at<uint32_t>(notify_req, off::kNotifyMask) >> i) & 1u)) continue;
        const uint64_t v = (i == 1u) ? vals[0] - at<uint64_t>(notify_req, off::kNotifyLastVbl) : vals[i];
        if (n >= 12u) {
            klog("IOMFB Packer put: ran out of space\n");
            n = 12u;
            continue;
        }
        if (mask0 & 0x80000000u) {
            args[n++] = static_cast<uint32_t>(v);
            args[n++] = v >> 32;
        } else {
            args[n++] = v;
        }
    }
    at<uint64_t>(notify_req, off::kNotifyLastVbl) = vals[0];
    return kpi_IOUserClient_sendAsyncResult64WithOptions(
        reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(notify_req) + off::kNotifyAsyncRef),
        kIOReturnSuccess, args, n, 1u);
}

IOReturn mfb_notify_swap_done_gated(void *self, uint32_t tag, void *, uint32_t *, uint32_t) noexcept {
    void *req = at<void *>(self, off::kCurrentSwap);
    if (!req || at<uint32_t>(req, off::kSwapStatus) != 0u) return kIOReturnUnsupported;
    SwapInfoBlob &b = g_blobs[g_blob_tail];
    b = SwapInfoBlob{tag,
                     0u,
                     at<uint64_t>(self, off::kVblTime),
                     0u,
                     at<uint64_t>(req, off::kSwapId),
                     at<uint32_t>(req, off::kSwapInfo),
                     0u};
    if (at<uint16_t>(self, off::kNotifyDeferred) != 0u) {
        g_blob_tail = (g_blob_tail + 1u) % kBlobRing;
        return kIOReturnSuccess;
    }
    while (g_blob_head != g_blob_tail) {
        kpi_IOMFBLegacy_swap_info_notify_dispatch_gated(self, &g_blobs[g_blob_head]);
        g_blob_head = (g_blob_head + 1u) % kBlobRing;
    }
    kpi_IOMFBLegacy_swap_info_notify_dispatch_gated(self, &b);
    return kIOReturnSuccess;
}

bool clean_queue_gated(void *self) noexcept {
    if (at<void *>(self, off::kCurrentSwap) || !at<void *>(self, off::kQueueFirst)) return false;
    if (vcall<bool>(self, kpi::kSlotMfbDropObsoleteSwaps)) return false;
    vcall<uint64_t>(self, kpi::kSlotMfbDropNoOpSwaps);
    vcall<uint64_t>(self, kpi::kSlotMfbDropAbortedSwaps, false);
    vcall<uint64_t>(self, kpi::kSlotMfbDropDummySwaps);
    return at<void *>(self, off::kQueueFirst) != nullptr;
}

/* Take queued swaps one at a time; each is drawn and completed before the next (AppleParavirtDisplay completes
 * asynchronously from its host's vsync interrupt and then calls swap_begin_gated again; here the vsync wait is
 * inside program_swap, so the loop does the same work in order). */
void mfb_swap_begin_gated(void *self) noexcept {
    while (clean_queue_gated(self)) {
        void *req = at<void *>(self, off::kQueueFirst);
        at<void *>(self, off::kCurrentSwap) = req;
        kpi_IOMFBLegacy_update_swap_info_state_gated(self, req, kSwapStateProgramming);

        void *next = at<void *>(req, off::kLinkNext);
        void **prev_next = at<void **>(req, off::kLinkPrev);
        if (next) {
            at<void **>(next, off::kLinkPrev) = prev_next;
        } else {
            at<void **>(self, off::kQueueLast) = prev_next;
        }
        *prev_next = next;

        if ((at<uint32_t>(req, off::kSwapStatus) & ~8u) == 0u) {
            program_swap(self, req);
            vcall<void>(self, kpi::kSlotMfbSwapCompleteGated);
        } else {
            vcall<void>(self, kpi::kSlotMfbDropSwap, req, false);
        }
    }
}

IOReturn mfb_do_power_state_change_gated(void *self) noexcept {
    const bool desired =
        at<uint32_t>(self, off::kPowerRequested) == 0u ? true : at<uint32_t>(self, off::kPowerOff) == 0u;
    if (desired == g_powered) return kIOReturnSuccess;
    g_powered = desired;
    klog("[MALUM-IOMFB] display power %s\n", desired ? "on" : "off");
    vcall<uint64_t>(self, kpi::kSlotMfbPowerstateNotify, true, desired);
    if (g_blank_on_power_off || desired) (void)mbox::blank_screen(!desired);
    if (desired && g_out.pixels) {
        /* Repaint whatever was last on screen. */
        if (g_out.lock) kpi_IOLockLock(g_out.lock);
        compose(g_out.pixels +
                    static_cast<size_t>(g_out.double_buffered ? (g_back ^ 1u) : 0u) * g_out.frame_bytes,
                Rect{0u, 0u, g_out.width, g_out.height});
        if (g_out.lock) kpi_IOLockUnlock(g_out.lock);
    }
    return kIOReturnSuccess;
}

/* --------------------------------------------------------- display attributes */

void dset(OSObject *dict, const char *key, OSObject *value) noexcept {
    if (dict && value) kpi_OSDictionary_setObject(dict, key, value);
    release(value);
}
void dnum(OSObject *dict, const char *key, uint64_t value, uint32_t bits = 32u) noexcept {
    dset(dict, key, kpi_OSNumber_withNumber(value, bits));
}
void dstr(OSObject *dict, const char *key, const char *value) noexcept {
    dset(dict, key, kpi_OSString_withCString(value));
}
void dbool(OSObject *dict, const char *key, bool value) noexcept {
    if (dict) kpi_OSDictionary_setObject(dict, key, value ? *kpi_kOSBooleanTrue : *kpi_kOSBooleanFalse);
}
void prop(void *self, const char *key, OSObject *value) noexcept {
    if (value) kpi_IORegistryEntry_setPropObj(self, key, value);
    release(value);
}

/* CIE xy from the EDID's 10-bit chromaticity fields, as 16.16 fixed point. */
OSObject *color_point(uint32_t x10, uint32_t y10) noexcept {
    OSObject *d = kpi_OSDictionary_withCapacity(3u);
    dnum(d, "X", x10 * 64u);
    dnum(d, "Y", y10 * 64u);
    dnum(d, "Gamma", 65536u);
    return d;
}

struct EdidTiming {
    uint32_t pixel_khz;
    uint32_t h_active, h_front, h_sync, h_back;
    uint32_t v_active, v_front, v_sync, v_back;
    bool h_positive, v_positive, interlaced;
    uint32_t h_mm, v_mm;
};

bool edid_preferred_timing(const uint8_t *e, EdidTiming &t) noexcept {
    const uint8_t *d = e + 54;
    const uint32_t clk = static_cast<uint32_t>(d[0]) | (static_cast<uint32_t>(d[1]) << 8);
    if (clk == 0u) return false;
    t.pixel_khz = clk * 10u;
    t.h_active = d[2] | ((d[4] & 0xf0u) << 4);
    const uint32_t h_blank = d[3] | ((d[4] & 0x0fu) << 8);
    t.v_active = d[5] | ((d[7] & 0xf0u) << 4);
    const uint32_t v_blank = d[6] | ((d[7] & 0x0fu) << 8);
    t.h_front = d[8] | ((d[11] & 0xc0u) << 2);
    t.h_sync = d[9] | ((d[11] & 0x30u) << 4);
    t.v_front = (d[10] >> 4) | ((d[11] & 0x0cu) << 2);
    t.v_sync = (d[10] & 0x0fu) | ((d[11] & 0x03u) << 4);
    if (t.h_front + t.h_sync > h_blank || t.v_front + t.v_sync > v_blank) return false;
    t.h_back = h_blank - t.h_front - t.h_sync;
    t.v_back = v_blank - t.v_front - t.v_sync;
    t.h_mm = d[12] | ((d[14] & 0xf0u) << 4);
    t.v_mm = d[13] | ((d[14] & 0x0fu) << 8);
    t.interlaced = (d[17] & 0x80u) != 0u;
    t.h_positive = (d[17] & 0x02u) != 0u;
    t.v_positive = (d[17] & 0x04u) != 0u;
    return true;
}

/* IOAVVideoTimingData: a 4-byte header, then the horizontal and vertical axes. Sync rates are signed 16.16:
 * the line rate in kHz and the frame rate in Hz. */
struct AvAxis {
    uint32_t total, active, sync_width, back_porch, front_porch;
    int32_t sync_rate;
    uint32_t sync_polarity, pixel_repetition;
};
struct AvTiming {
    uint32_t header;
    AvAxis h, v;
    uint32_t tail[3];
};
static_assert(sizeof(AvTiming) == 80, "IOAVVideoTimingData layout");

OSObject *make_color_element(uint32_t id, uint32_t depth) noexcept {
    OSObject *c = kpi_IOAVVideoColorElement_withCapabilities(
        2u /* HDMI-class standard */, depth, 0u /* RGB */, 0u /* full range */, 0u /* SDR */,
        16u /* colorimetry, as AppleParavirtDisplay */, false, nullptr, nullptr, nullptr, nullptr);
    if (c) {
        at<uint64_t>(c, 16) = id | kColorId; // element ID
        at<uint32_t>(c, 24) = id | kColorId; // score
    }
    return c;
}

void publish_attributes(void *self) noexcept {
    const bool av = kpi_OSKextLoadKextWithIdentifier("com.apple.iokit.IOAVFamily") == 0;

    /* Stable identity across boots: derived from the monitor's EDID vendor/product/serial block. */
    uint8_t id[16] = {'M', 'A', 'L', 'U', 'M', 'H', 'D', 'M', 'I', 0, 0, 0, 0, 0, 0, 0};
    if (g_has_edid) {
        for (uint32_t i = 0u; i < 7u; ++i)
            id[9u + i] = g_edid[8u + i];
    }
    char uuid[37];
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (uint32_t i = 0u, o = 0u; i < 16u; ++i) {
        if (i == 4u || i == 6u || i == 8u || i == 10u) uuid[o++] = '-';
        uuid[o++] = kHex[id[i] >> 4];
        uuid[o++] = kHex[id[i] & 15u];
        uuid[o] = 0;
    }
    kpi_IORegistryEntry_setPropStr(self, "IOMFBUUID", uuid);
    kpi_IORegistryEntry_setPropBool(self, "external", true);
    kpi_IORegistryEntry_setPropU64(self, "primary", 0u, 32u);

    EdidTiming t{};
    const bool have_timing = g_has_edid && edid_preferred_timing(g_edid, t) && t.h_active == g_out.width &&
                             t.v_active == g_out.height && !t.interlaced;
    const uint32_t h_mm = (have_timing && t.h_mm) ? t.h_mm : g_out.width_cm * 10u;
    const uint32_t v_mm = (have_timing && t.v_mm) ? t.v_mm : g_out.height_cm * 10u;

    OSObject *attrs = kpi_OSDictionary_withCapacity(16u);
    OSObject *product = kpi_OSDictionary_withCapacity(6u);
    dstr(product, "ManufacturerID",
         (g_out.manufacturer && g_out.manufacturer[0]) ? g_out.manufacturer : "MLM");
    dnum(product, "ProductID", g_has_edid ? (g_edid[10] | (g_edid[11] << 8)) : 0u);
    dnum(product, "SerialNumber",
         g_has_edid ? (g_edid[12] | (g_edid[13] << 8) | (g_edid[14] << 16) |
                       (static_cast<uint32_t>(g_edid[15]) << 24))
                    : 0u);
    dstr(product, "ProductName",
         (g_out.product_name && g_out.product_name[0]) ? g_out.product_name : "HDMI Display");
    dnum(product, "WeekOfManufacture", g_has_edid ? g_edid[16] : 0u);
    dnum(product, "YearOfManufacture", g_has_edid ? g_edid[17] + 1990u : 2024u);
    dset(attrs, "ProductAttributes", product);
    dbool(attrs, "SupportsPQEOTF", false);

    /* Chromaticity: sRGB primaries unless the EDID says otherwise. */
    uint32_t rx = 655, ry = 338, gx = 307, gy = 614, bx = 154, by = 61, wx = 320, wy = 337;
    if (g_has_edid) {
        const uint8_t *e = g_edid;
        rx = (e[27] << 2) | ((e[25] >> 6) & 3u);
        ry = (e[28] << 2) | ((e[25] >> 4) & 3u);
        gx = (e[29] << 2) | ((e[25] >> 2) & 3u);
        gy = (e[30] << 2) | (e[25] & 3u);
        bx = (e[31] << 2) | ((e[26] >> 6) & 3u);
        by = (e[32] << 2) | ((e[26] >> 4) & 3u);
        wx = (e[33] << 2) | ((e[26] >> 2) & 3u);
        wy = (e[34] << 2) | (e[26] & 3u);
    }
    OSObject *chroma = kpi_OSDictionary_withCapacity(3u);
    dset(chroma, "Red", color_point(rx, ry));
    dset(chroma, "Green", color_point(gx, gy));
    dset(chroma, "Blue", color_point(bx, by));
    dset(attrs, "Chromaticity", chroma);
    dbool(attrs, "DefaultColorSpaceIsSRGB", false);
    dset(attrs, "DefaultWhitePoint", color_point(wx, wy));
    dbool(attrs, "SupportsStandby", true);
    dnum(attrs, "ContinuousFrequencySupport", 3u);
    dnum(attrs, "MaxHorizontalImageSize", h_mm);
    dnum(attrs, "MaxVerticalImageSize", v_mm);
    dnum(attrs, "NativeFormatHorizontalPixels", g_out.width);
    dnum(attrs, "NativeFormatVerticalPixels", g_out.height);
    dnum(attrs, "PreciseAspectRatio",
         (static_cast<uint64_t>(g_out.width) << 16) / (g_out.height ? g_out.height : 1u));
    prop(self, "DisplayAttributes", attrs);

    OSObject *transport = kpi_OSDictionary_withCapacity(2u);
    dstr(transport, "Upstream", "Other");
    dstr(transport, "Downstream", "Other");
    prop(self, "Transport", transport);

    if (av) {
        OSObject *colors = kpi_OSArray_withCapacity(1u);
        OSObject *color = make_color_element(0u, 8u);
        if (colors && color) kpi_OSArray_setObject(colors, color);
        release(color);

        AvTiming td{};
        const uint64_t refresh_mhz = g_out.refresh_mhz ? g_out.refresh_mhz : 60000u;
        td.h.active = g_out.width;
        td.v.active = g_out.height;
        if (have_timing) {
            const uint32_t h_total = t.h_active + t.h_front + t.h_sync + t.h_back;
            const uint32_t v_total = t.v_active + t.v_front + t.v_sync + t.v_back;
            td.h = AvAxis{h_total,
                          t.h_active,
                          t.h_sync,
                          t.h_back,
                          t.h_front,
                          static_cast<int32_t>((static_cast<uint64_t>(t.pixel_khz) << 16) / h_total),
                          t.h_positive ? 1u : 0u,
                          0u};
            td.v = AvAxis{v_total,
                          t.v_active,
                          t.v_sync,
                          t.v_back,
                          t.v_front,
                          static_cast<int32_t>((static_cast<uint64_t>(t.pixel_khz) * 1000u << 16) /
                                               (static_cast<uint64_t>(h_total) * v_total)),
                          t.v_positive ? 1u : 0u,
                          0u};
        } else {
            td.v.sync_rate = static_cast<int32_t>((refresh_mhz << 16) / 1000u);
            td.h.sync_rate = static_cast<int32_t>((refresh_mhz * g_out.height << 16) / 1000000u);
        }
        OSObject *timing = kpi_IOAVVideoTimingElement_withData(&td, 2u, 4u);
        OSObject *timings = kpi_OSArray_withCapacity(1u);
        if (timing) {
            at<uint64_t>(timing, 16) = kTimingId; // element ID
            at<uint32_t>(timing, 24) = kTimingId; // score (1000 - index)
            if (colors) vcall<bool>(timing, kpi::kSlotAvTimingSetColorElements, colors);
            if (timings) kpi_OSArray_setObject(timings, timing);
        }
        release(timing);
        prop(self, "ColorElements", colors);
        prop(self, "TimingElements", timings);
        klog("[MALUM-IOMFB] timing %ux%u h(total %u sync %u bp %u fp %u rate 0x%x) v(total %u sync %u bp %u "
             "fp %u "
             "rate 0x%x) from %s\n",
             td.h.active, td.v.active, td.h.total, td.h.sync_width, td.h.back_porch, td.h.front_porch,
             static_cast<uint32_t>(td.h.sync_rate), td.v.total, td.v.sync_width, td.v.back_porch,
             td.v.front_porch, static_cast<uint32_t>(td.v.sync_rate), have_timing ? "EDID" : "scanout mode");
    } else {
        klog("[MALUM-IOMFB] IOAVFamily not loadable: no TimingElements/ColorElements\n");
    }

    OSObject *max_src = kpi_OSDictionary_withCapacity(5u);
    dnum(max_src, "MaxSrcBufferWidth", 4096u);
    dnum(max_src, "MaxSrcBufferHeight", 4096u);
    dnum(max_src, "MaxSrcRectWidth", 4096u);
    dnum(max_src, "MaxSrcRectTotal", 0u);
    dnum(max_src, "IOMFBMaxCompressedSizeInBytes", 0u);
    prop(self, "IOMFBMaxSrcPixels", max_src);

    OSObject *scaling = kpi_OSDictionary_withCapacity(2u);
    dnum(scaling, "RGBLayer_MinScaleFraction", 4u);
    dnum(scaling, "RGBLayer_MaxScale", 4u);
    prop(self, "IOMFBScalingLimits", scaling);

    kpi_IORegistryEntry_setPropU64(self, "CursorPlane", 1u, 32u);
    if (g_has_edid)
        prop(self, "IODisplayEDID", reinterpret_cast<OSObject *>(kpi_OSData_withBytes(g_edid, 128u)));
}

bool mfb_start(void *self, IOService *provider) noexcept {
    publish_attributes(self);
    const bool ok = g_legacy_start(self, provider);
    if (ok) {
        /* AppleParavirtDisplay::createDisplayAttributes: select the preferred mode, then report the display as
         * connected; until then WindowServer sees "hotplug state not active" and never swaps. */
        const IOReturn mode = vcall<IOReturn>(self, kpi::kSlotMfbSetDigitalOutMode, kColorId, kTimingId);
        if (mode == kIOReturnSuccess) {
            vcall<void>(self, kpi::kSlotMfbHotPlugNotify, static_cast<uint64_t>(1u));
        }
        klog("[MALUM-IOMFB] digital out mode -> 0x%x, hotplug %s\n", static_cast<uint32_t>(mode),
             mode == kIOReturnSuccess ? "connected" : "NOT signalled");
    }
    klog("[MALUM-IOMFB] IOMobileFramebufferLegacy::start -> %u (%ux%u @ %u.%03u Hz, %s buffered)\n",
         ok ? 1u : 0u, g_out.width, g_out.height, g_out.refresh_mhz / 1000u, g_out.refresh_mhz % 1000u,
         g_out.double_buffered ? "double" : "single");
    return ok;
}

/* IOMobileFramebufferLegacy::start blocks until IOSurfaceRoot exists, so it runs here, off the boot path. */
void start_thread(void *) noexcept {
    const bool ok = vcall<bool>(g_self, kpi::kSlotStart, g_provider);
    g_started = ok;
}

/* The base display's VBL clock is advanced by note_vbl_ISR; hardware calls it from the vsync ISR even when no
 * swap is queued. Calling it from program_swap as well double-ticks the clock (and wakes display clients twice
 * per frame), so it runs only on this fixed-period thread. */
void vbl_thread(void *) noexcept {
    (void)make_current_thread_realtime(static_cast<uint32_t>(g_period_us), 500u);
    while (!g_started) kpi_IOSleep(5u);
    uint64_t next = now_usec() + g_period_us;
    for (;;) {
        uint64_t now = now_usec();
        if (next > now) {
            kpi_IOSleep(static_cast<unsigned int>((next - now + 999u) / 1000u));
        }
        if (g_self) kpi_IOMFBLegacy_note_vbl_ISR(g_self, g_period_ns);
        next += g_period_us;
        now = now_usec();
        if (next < now) next = now + g_period_us;
    }
}

} // namespace

IOService *start(IOService *provider, const Scanout &scanout) noexcept {
    if (g_self || !provider || !scanout.pixels || !scanout.width || !scanout.height) return nullptr;
    g_out = scanout;
    g_provider = provider;
    g_has_edid = scanout.edid != nullptr;
    if (g_has_edid) {
        for (uint32_t i = 0u; i < 128u; ++i)
            g_edid[i] = scanout.edid[i];
    }
    if (g_out.refresh_mhz >= 23000u && g_out.refresh_mhz <= 240000u) {
        g_period_ns = static_cast<uint32_t>(1000000000000ULL / g_out.refresh_mhz);
        g_period_us = g_period_ns / 1000u;
    }

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool meta_ok =
        g_meta.init("MalumHDMIFramebuffer", &kpi_gMetaClass_IOMobileFramebufferLegacy, kInstanceSize,
                    [](const OSMetaClass *) noexcept -> OSObject * { return nullptr; });
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!meta_ok) return nullptr;

    g_vptr = clone_vtable(kpi_vtable_IOMobileFramebufferLegacy, kpi::kVtableSlotsIOMobileFramebufferLegacy);
    g_self = kpi_IOMallocData(kInstanceSize);
    if (!g_vptr || !g_self) {
        g_self = nullptr;
        return nullptr;
    }
    g_legacy_start = reinterpret_cast<StartFn>(kpi_vtable_IOMobileFramebufferLegacy[2u + kpi::kSlotStart]);
    uint32_t blank = 0u;
    (void)kpi_PE_parse_boot_argn("malum_iomfb_blank", &blank, sizeof(blank));
    g_blank_on_power_off = blank != 0u;
    uint32_t linear = 0u;
    (void)kpi_PE_parse_boot_argn("malum_iomfb_linear", &linear, sizeof(linear));
    g_half_linear = linear != 0u;
    build_half_lut();

    set_vslot(g_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_vptr, kpi::kSlotGetMetaClass, mfb_getMetaClass);
    set_vslot(g_vptr, kpi::kSlotStart, mfb_start);
    set_vslot(g_vptr, kpi::kSlotMfbDisplayWidth, mfb_display_width);
    set_vslot(g_vptr, kpi::kSlotMfbDisplayHeight, mfb_display_height);
    set_vslot(g_vptr, kpi::kSlotMfbGetDisplaySize, mfb_get_display_size);
    /* Hardware hooks (AppleParavirtDisplay's overrides, the pure virtuals among them). */
    set_vslot(g_vptr, kpi::kSlotMfbStartHardware, mfb_start_hardware);
    set_vslot(g_vptr, kpi::kSlotMfbStopHardwareGated, mfb_stop_hardware_gated);
    set_vslot(g_vptr, kpi::kSlotMfbSwapBeginGated, mfb_swap_begin_gated);
    set_vslot(g_vptr, kpi::kSlotMfbVerifySwap, mfb_verify_swap);
    set_vslot(g_vptr, kpi::kSlotMfbDoPowerStateChangeGated, mfb_do_power_state_change_gated);
    set_vslot(g_vptr, kpi::kSlotMfbSetNotifyTagMaskGated, mfb_set_notify_tag_mask_gated);
    set_vslot(g_vptr, kpi::kSlotMfbSupportedFrameInfo, mfb_unsupported);
    set_vslot(g_vptr, kpi::kSlotMfbFactoryPortal, mfb_unsupported);
    set_vslot(g_vptr, kpi::kSlotMfbExecFactoryConfigs, mfb_unsupported);
    set_vslot(g_vptr, kpi::kSlotMfbSetFrameInfoNotifState, mfb_nothing);
    set_vslot(g_vptr, kpi::kSlotMfbDoSwapInfoNotify, mfb_do_swap_info_notify_gated);
    set_vslot(g_vptr, kpi::kSlotMfbNotifySwapDone, mfb_notify_swap_done_gated);
    set_vslot(g_vptr, kpi::kSlotMfbNotifyCrcReady, mfb_nothing);
    set_vslot(g_vptr, kpi::kSlotMfbAreTimingsEnabled, mfb_are_timings_enabled);
    set_vslot(g_vptr, kpi::kSlotMfbSwapLayerMap, mfb_success);
    set_vslot(g_vptr, kpi::kSlotMfbSurfaceLayerMap, mfb_success);
    set_vslot(g_vptr, kpi::kSlotMfbSurfaceLayerUnmap, mfb_nothing);
    set_vslot(g_vptr, kpi::kSlotMfbGetProtectionOptions, mfb_get_protection_options);
    set_vslot(g_vptr, kpi::kSlotMfbSetDigitalOutMode, mfb_set_digital_out_mode);

    kpi_bzero(g_self, kInstanceSize);
    kpi_IOMobileFramebufferLegacy_ctor(g_self, g_meta.as_meta());
    install_vptr(g_self, g_vptr);
    kpi_OSMetaClass_instanceConstructed(g_meta.as_meta());
    if (!kpi_IOMobileFramebufferLegacy_init(g_self, nullptr)) {
        klog("[MALUM-IOMFB] IOMobileFramebufferLegacy::init failed\n");
        g_self = nullptr;
        return nullptr;
    }
    at<uint32_t>(g_self, off::kDisplayWidth) = g_out.width;
    at<uint32_t>(g_self, off::kDisplayHeight) = g_out.height;

    auto *svc = static_cast<IOService *>(g_self);
    kpi_IORegistryEntry_setName(svc, "MalumHDMIFramebuffer", nullptr);
    kpi_IORegistryEntry_setPropStr(svc, "IOClass", "MalumHDMIFramebuffer");
    kpi_IORegistryEntry_setPropStr(svc, "IOName", "display0");
    if (!kpi_IOService_attach(svc, provider)) {
        klog("[MALUM-IOMFB] attach to provider failed\n");
        return nullptr;
    }
    (void)kpi_IOCreateThread(start_thread, nullptr);
    (void)kpi_IOCreateThread(vbl_thread, nullptr);
    klog("[MALUM-IOMFB] MalumHDMIFramebuffer created (%ux%u stride %u), starting\n", g_out.width,
         g_out.height, g_out.stride);
    return svc;
}

} // namespace ravyn::display::iomfb
