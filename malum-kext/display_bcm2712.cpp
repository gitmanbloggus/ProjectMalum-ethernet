/* Clean-room Raspberry Pi 5 (BCM2712) Display & TimeSync-MAC bring-up for macOS 27.2.1 (vma2).
 *
 * Provides:
 *   1. Live VideoCore HDMI (or reserved 1024x768x32 fallback) framebuffer + IOBootFramebuffer.
 *   2. Clean-room `RavynPi5MobileFramebuffer` (IOMobileFramebuffer subclass) +
 *      `IOMobileFramebufferRavynUserClient` (IOSurface scanout -> live 1024x768x32 FB)
 *      so macOS 27 WindowServer / SkyLight / QuartzCore composites frames natively.
 *   3. Minimal `RavynPi5EthernetStub` (IOEthernetInterface subclass carrying Pi 5's real
 *      6-byte MAC address) so `IOTimeSyncClockManager` derives its PTP ClockID and
 *      registers immediately, unblocking `clocksyncd` -> `CAWindowServer`.
 */

#include "display_bcm2712.hpp"
#include "eth_rp1_macb.hpp"
#include "iomfb_pi5.hpp"
#include "vc_mailbox.hpp"
#include "malum_platform.hpp"
#include "vma2_kpi.hpp"

namespace ravyn::display {

namespace {

inline constexpr uint32_t kProvInstanceSize = 0x180u;
inline constexpr uint32_t kMfbInstanceSize  = 0x2000u;
inline constexpr uint32_t kUcInstanceSize = 0x300u;
inline constexpr uint32_t kEthInstanceSize  = 0x200u;

CustomMetaClass g_prov_meta{};
uint64_t *g_prov_vptr = nullptr;
void *g_prov_instance = nullptr;
IOService *g_boot_fb = nullptr;
FramebufferDesc g_fb{};
IOMemoryDescriptor *g_fb_md = nullptr;
IOMemoryMap *g_fb_map = nullptr;
uint8_t *g_fb_pixels = nullptr;
IOLock *g_fb_lock = nullptr;
bool g_fb_double_buffered = false;
uint32_t g_fb_back_idx = 0u;
uint32_t g_fb_frame_bytes = 0u;
uint64_t g_vsync_flips = 0ULL;
uint64_t g_last_flip_us = 0ULL;
uint64_t g_frame_dt_accum_us = 0ULL;
uint32_t g_display_count = 1u;
uint8_t g_edid_block0[128]{};
bool g_has_edid = false;
mbox::EdidMode g_edid_mode{};

/* IOMobileFramebuffer + UserClient state */
CustomMetaClass g_mfb_meta{};
CustomMetaClass g_mfb_uc_meta{};
uint64_t *g_mfb_vptr = nullptr;
uint64_t *g_mfb_uc_vptr = nullptr;
void *g_mfb_instance = nullptr;
uint32_t g_mfb_display_id = 1u;
using DtorFn = void (*)(void *);
DtorFn g_mfb_uc_base_dtor = nullptr;
IOSurfaceRoot *g_surface_root = nullptr;

/* Minimal IOEthernetInterface stub for IOTimeSyncClockManager */
CustomMetaClass g_eth_ctrl_meta{};
CustomMetaClass g_eth_if_meta{};
uint64_t *g_eth_ctrl_vptr = nullptr;
uint64_t *g_eth_if_vptr = nullptr;
void *g_eth_ctrl_instance = nullptr;
void *g_eth_if_instance = nullptr;

struct ScanoutRect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};

/* One scanout layer as WindowServer last configured it. A swap only carries the layers it changes
 * (updates bitmask); the others keep their surface and rectangles, so every frame is recomposited from
 * this state rather than from the swap alone. */
struct MfbLayer {
    uint32_t sid;
    ScanoutRect src;
    ScanoutRect dst;
    bool on;
};

inline constexpr uint32_t kMfbLayers = 3u;

struct MfbUcState {
    MfbLayer layers[kMfbLayers];
    uint32_t layer_logs;
    task_t owner;
    IOLock *lock;
    bool closed;
    bool swapping;
    bool powered;
    uint32_t ticket;
    uint32_t completed_ticket;
    uint32_t background;
    uint32_t presentations;
    uint32_t completed_slots[16];
    uint64_t logged_mask[2];
};

inline constexpr uint32_t kUcStateOffset = 0x180u;
static_assert(kUcStateOffset + sizeof(MfbUcState) <= kUcInstanceSize, "MfbUcState overflows the user client");

inline MfbUcState *uc_state(void *self) noexcept {
    return reinterpret_cast<MfbUcState *>(static_cast<uint8_t *>(self) + kUcStateOffset);
}

const OSMetaClass *prov_getMetaClass(const void *) noexcept { return g_prov_meta.as_meta(); }
const OSMetaClass *mfb_getMetaClass(const void *) noexcept { return g_mfb_meta.as_meta(); }
const OSMetaClass *mfb_uc_getMetaClass(const void *) noexcept { return g_mfb_uc_meta.as_meta(); }
const OSMetaClass *eth_ctrl_getMetaClass(const void *) noexcept { return g_eth_ctrl_meta.as_meta(); }
const OSMetaClass *eth_if_getMetaClass(const void *) noexcept { return g_eth_if_meta.as_meta(); }
uint32_t mfb_display_width(const void *) noexcept { return g_fb.width; }
uint32_t mfb_display_height(const void *) noexcept { return g_fb.height; }
void mfb_get_display_size(const void *, uint32_t *w, uint32_t *h) noexcept {
    if (w) *w = g_fb.width;
    if (h) *h = g_fb.height;
}
uint32_t mfb_get_framebuffer_id(const void *) noexcept { return g_mfb_display_id; }
bool eth_if_isPrimary(const void *) noexcept { return true; }
bool eth_if_isRegistered(const void *) noexcept { return true; }
void *eth_if_getController(const void *) noexcept { return g_eth_ctrl_instance; }
const char *eth_if_getNamePrefix(const void *) noexcept { return "en"; }
uint32_t eth_if_getUnitNumber(const void *) noexcept { return 0u; }
void *eth_if_getIfnet(const void *) noexcept { return ravyn::eth::get_ifnet(); }
OSObject *alloc_null(const OSMetaClass *) noexcept { return nullptr; }
void dtor_noop(void *) noexcept {}

template <typename Ret, typename... Args>
inline Ret vcall(void *obj, uint32_t slot, Args... args) noexcept {
    auto *vt = *reinterpret_cast<uint64_t **>(obj);
    using Fn = Ret (*)(void *, Args...);
    return reinterpret_cast<Fn>(vt[slot])(obj, args...);
}

IOSurfaceRoot *get_surface_root() noexcept {
    if (g_surface_root) return g_surface_root;
    OSDictionary *match = kpi_IOService_serviceMatching("IOSurfaceRoot", nullptr);
    if (!match) return nullptr;
    IOService *svc = kpi_IOService_copyMatchingService(match);
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(match));
    if (svc) {
        g_surface_root = reinterpret_cast<IOSurfaceRoot *>(svc);
    }
    return g_surface_root;
}

void composite_bgra_layer(uint8_t *dst_fb, const uint8_t *src_bytes, uint32_t src_w, uint32_t src_h,
                          uint32_t src_pitch, uint32_t src_len,
                          const ScanoutRect &s, const ScanoutRect &d,
                          bool first_opaque) noexcept {
    if (!dst_fb || !src_bytes) return;
    if (s.x < 0 || s.y < 0 || s.width <= 0 || s.height <= 0 ||
        d.x < 0 || d.y < 0 || d.width <= 0 || d.height <= 0) return;
    if (static_cast<uint32_t>(s.x + s.width) > src_w ||
        static_cast<uint32_t>(s.y + s.height) > src_h ||
        static_cast<uint32_t>(d.x + d.width) > g_fb.width ||
        static_cast<uint32_t>(d.y + d.height) > g_fb.height) return;
    if (static_cast<uint64_t>(src_pitch) * src_h > src_len) return;

    const bool unscaled = (s.width == d.width && s.height == d.height);
    if (unscaled && first_opaque) {
        /* Fast 64-bit 4x-unrolled vectorized scanout copy (8 pixels = 32B/iter, ~8x faster!) */
        constexpr uint64_t kAlphaMask64 = 0xff000000ff000000ULL;
        const uint32_t w = static_cast<uint32_t>(d.width);
        const uint32_t w8 = w & ~7u;
        for (int32_t y = 0; y < d.height; ++y) {
            const auto *in32 = reinterpret_cast<const uint32_t *>(
                src_bytes + static_cast<uint64_t>(s.y + y) * src_pitch) + s.x;
            auto *out32 = reinterpret_cast<uint32_t *>(
                dst_fb + static_cast<uint64_t>(d.y + y) * g_fb.stride) + d.x;
            uint32_t x = 0u;
            if (((reinterpret_cast<uintptr_t>(in32) | reinterpret_cast<uintptr_t>(out32)) & 7u) == 0u) {
                const auto *in64 = reinterpret_cast<const uint64_t *>(in32);
                auto *out64 = reinterpret_cast<uint64_t *>(out32);
                for (; x < w8; x += 8u) {
                    const uint32_t q = x >> 1;
                    out64[q + 0u] = in64[q + 0u] | kAlphaMask64;
                    out64[q + 1u] = in64[q + 1u] | kAlphaMask64;
                    out64[q + 2u] = in64[q + 2u] | kAlphaMask64;
                    out64[q + 3u] = in64[q + 3u] | kAlphaMask64;
                }
            }
            for (; x < w; ++x) {
                out32[x] = in32[x] | 0xff000000u;
            }
        }
        return;
    }

    for (int32_t y = 0; y < d.height; ++y) {
        const uint32_t sy = unscaled
            ? static_cast<uint32_t>(s.y + y)
            : static_cast<uint32_t>(s.y + (static_cast<uint64_t>(y) * static_cast<uint32_t>(s.height)) /
                                          static_cast<uint32_t>(d.height));
        const auto *in = reinterpret_cast<const uint32_t *>(src_bytes + static_cast<uint64_t>(sy) * src_pitch);
        auto *out = reinterpret_cast<uint32_t *>(dst_fb + static_cast<uint64_t>(d.y + y) * g_fb.stride) + d.x;
        for (int32_t x = 0; x < d.width; ++x) {
            const uint32_t sx = unscaled
                ? static_cast<uint32_t>(s.x + x)
                : static_cast<uint32_t>(s.x + (static_cast<uint64_t>(x) * static_cast<uint32_t>(s.width)) /
                                              static_cast<uint32_t>(d.width));
            const uint32_t color = in[sx];
            const uint32_t alpha = color >> 24;
            if (first_opaque || alpha == 255u) {
                out[x] = color | 0xff000000u;
            } else if (alpha != 0u) {
                const uint32_t old = out[x];
                const uint32_t inv = 255u - alpha;
                uint32_t res = 0xff000000u;
                for (uint32_t sh = 0; sh < 24u; sh += 8u) {
                    uint32_t c = ((color >> sh) & 0xffu) +
                                 ((((old >> sh) & 0xffu) * inv + 127u) / 255u);
                    res |= (c > 255u ? 255u : c) << sh;
                }
                out[x] = res;
            }
        }
    }
}

void clear_fb_color(uint8_t *dst_fb, uint32_t rgba_bg) noexcept {
    if (!dst_fb) return;
    const uint32_t bg = (rgba_bg & 0xff00ff00u) |
                        ((rgba_bg & 0xffu) << 16) | ((rgba_bg >> 16) & 0xffu);
    const uint64_t bg64 = (static_cast<uint64_t>(bg) << 32) | bg;
    for (uint32_t y = 0; y < g_fb.height; ++y) {
        auto *row = reinterpret_cast<volatile uint64_t *>(dst_fb + static_cast<uint64_t>(y) * g_fb.stride);
        for (uint32_t x = 0; x < (g_fb.width >> 1); ++x) {
            row[x] = bg64;
        }
    }
}

/* =========================================================================
 * IOMobileFramebufferRavynUserClient virtual methods
 * ========================================================================= */
void mfb_uc_dtor_d1(void *self) noexcept {
    auto *st = uc_state(self);
    if (IOLock *lk = st->lock) {
        kpi_IOLockLock(lk);
        st->closed = true;
        if (!st->powered) {
            st->powered = true;
            mbox::blank_screen(false);
        }
        st->lock = nullptr;
        kpi_IOLockUnlock(lk);
        kpi_IOLockFree(lk);
    }
    if (g_mfb_uc_base_dtor) g_mfb_uc_base_dtor(self);
}

void mfb_uc_dtor_d0(void *self) noexcept {
    mfb_uc_dtor_d1(self);
    kpi_IOFreeData(self, kUcInstanceSize);
}

bool mfb_uc_initWithTask4(void *self, task_t task, void *security, uint32_t type,
                          OSDictionary *props) noexcept {
    if (!kpi_IOUserClient_initWithTask4(self, task, security, type, props)) return false;
    auto *st = uc_state(self);
    mem_zero(st, sizeof(*st));
    st->owner = task;
    st->lock = kpi_IOLockAlloc();
    st->powered = true;
    st->background = 0xff000000u;
    return st->lock != nullptr;
}

IOReturn mfb_uc_clientClose(void *self) noexcept {
    auto *st = uc_state(self);
    if (st->lock) {
        kpi_IOLockLock(st->lock);
        st->closed = true;
        st->swapping = false;
        /* A client that powered the display off and then exited (or crashed) must not leave
         * HDMI blanked for everyone else. */
        if (!st->powered) {
            st->powered = true;
            mbox::blank_screen(false);
        }
        kpi_IOLockUnlock(st->lock);
    }
    kpi_IOService_terminate(static_cast<IOService *>(self), 0u);
    return kIOReturnSuccess;
}

IOReturn handle_swap_submit(MfbUcState *st, const uint32_t *in, uint32_t in_size) noexcept {
    if (!in || in_size < 0x108u) return kIOReturnBadArgument;
    if (!st->swapping) return kIOReturnNotReady;
    const uint32_t req_ticket = in[0x50u / 4u];
    st->swapping = false;

    const uint32_t updates = in[0xd8u / 4u];
    uint32_t disabled = in[0xdcu / 4u];
    const uint32_t mode = in[0x104u / 4u];
    if (mode == 8u && updates == 1u && disabled == 1u && in[0x54u / 4u] != 0u) {
        disabled = 0u;
    }
    if (updates & 0x80000000u) {
        st->background = in[0xe0u / 4u];
    }

    if (st->presentations < 10u) {
        klog("[RAVYN-IOMFB] swap #%u sz=0x%x ticket=%u/%u upd=0x%x dis=0x%x ids=%u,%u,%u bg=0x%x\n",
             st->presentations, in_size, req_ticket, st->ticket, updates, disabled,
             in[0x54u / 4u], in[0x58u / 4u], in[0x5cu / 4u], st->background);
    }

    for (uint32_t i = 0; i < kMfbLayers; ++i) {
        MfbLayer &l = st->layers[i];
        if (updates & (1u << i)) {
            const MfbLayer before = l;
            l.sid = in[0x54u / 4u + i];
            mem_copy(&l.src, in + (0x60u / 4u) + i * 4u, sizeof(l.src));
            mem_copy(&l.dst, in + (0xa8u / 4u) + i * 4u, sizeof(l.dst));
            l.on = (l.sid != 0u);
            if (st->layer_logs < 60u &&
                (before.on != l.on || before.dst.x != l.dst.x || before.dst.y != l.dst.y ||
                 before.dst.width != l.dst.width || before.dst.height != l.dst.height ||
                 before.src.width != l.src.width || before.src.height != l.src.height)) {
                ++st->layer_logs;
                klog("[RAVYN-IOMFB] layer %u sid=%u src=%d,%d %dx%d dst=%d,%d %dx%d dis=0x%x\n", i, l.sid,
                     l.src.x, l.src.y, l.src.width, l.src.height, l.dst.x, l.dst.y, l.dst.width, l.dst.height,
                     disabled);
            }
        }
        if (disabled & (1u << i)) l.on = false;
    }

    IOSurfaceRoot *root = get_surface_root();
    if (g_fb_lock) kpi_IOLockLock(g_fb_lock);
    if (st->powered && g_fb_pixels) {
        const uint32_t target_idx = g_fb_double_buffered ? g_fb_back_idx : 0u;
        uint8_t *dst_fb = g_fb_pixels + static_cast<size_t>(target_idx) * g_fb_frame_bytes;
        bool drew_any = false;
        for (uint32_t i = 0; i < kMfbLayers; ++i) {
            if (!st->layers[i].on) continue;
            const uint32_t sid = st->layers[i].sid;
            if (!sid || !root) continue;
            IOSurface *surf = kpi_IOSurfaceRoot_lookupSurface(root, sid, st->owner);
            if (!surf) continue;
            IOMemoryDescriptor *md = kpi_IOSurface_getMemoryDescriptor(surf);
            if (md) {
                IOMemoryMap *mp = kpi_IOMemoryDescriptor_map(md, 0u);
                if (mp) {
                    const uintptr_t va = kpi_IOMemoryMap_getVirtualAddress(mp);
                    if (va != 0u) {
                        ScanoutRect src = st->layers[i].src;
                        ScanoutRect dst = st->layers[i].dst;
                        const uint32_t sw = kpi_IOSurface_getWidth(surf);
                        const uint32_t sh = kpi_IOSurface_getHeight(surf);
                        const uint32_t sp = kpi_IOSurface_getBytesPerRow(surf);
                        const uint64_t slen64 = kpi_IOMemoryDescriptor_getLength(md);
                        uint64_t min_row_bytes = 0ULL;
                        uint64_t req_surface_bytes = 0ULL;
                        const bool surf_valid =
                            (sw > 0u && sh > 0u && platform::checked_mul_u64(sw, 4ULL, min_row_bytes) &&
                             sp >= min_row_bytes && platform::checked_mul_u64(sh, sp, req_surface_bytes) &&
                             req_surface_bytes <= slen64);
                        const uint32_t slen =
                            (slen64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(slen64);
                        if (src.width == 0 || src.height == 0) {
                            src = {0, 0, static_cast<int32_t>(sw), static_cast<int32_t>(sh)};
                        }
                        if (dst.width == 0 || dst.height == 0) {
                            dst = {0, 0, static_cast<int32_t>(g_fb.width), static_cast<int32_t>(g_fb.height)};
                        }
                        const bool covers_full = (dst.x == 0 && dst.y == 0 &&
                                                  static_cast<uint32_t>(dst.width) == g_fb.width &&
                                                  static_cast<uint32_t>(dst.height) == g_fb.height);
                        if (!drew_any && !covers_full) {
                            clear_fb_color(dst_fb, st->background);
                        }
                        if (surf_valid) {
                            composite_bgra_layer(dst_fb, reinterpret_cast<const uint8_t *>(va), sw, sh, sp,
                                                 slen, src, dst, !drew_any && covers_full);
                            drew_any = true;
                        }
                    }
                    kpi_OSObject_release(reinterpret_cast<const OSObject *>(mp));
                }
            }
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(surf));
        }
        if (drew_any) {
            cpu_cache_clean_inv(dst_fb, g_fb_frame_bytes);
            if (g_fb_double_buffered) {
                /* Tear-free 60 Hz hardware HDMI page-flip synchronized to VideoCore VSync */
                if (g_has_edid) mbox::wait_vsync();
                mbox::set_virtual_offset(0u, target_idx * g_fb.height);
                const uint64_t flip_now = now_usec();
                if (g_last_flip_us != 0ULL && flip_now > g_last_flip_us) {
                    const uint64_t dt = flip_now - g_last_flip_us;
                    if (dt < 1000000ULL) g_frame_dt_accum_us += dt;
                }
                g_last_flip_us = flip_now;
                ++g_vsync_flips;
                if ((g_vsync_flips % 300ULL) == 0ULL && g_vsync_flips > 0ULL) {
                    const uint64_t avg_us = g_frame_dt_accum_us / g_vsync_flips;
                    klog("[PI5-DISP] VSync telemetry: flips=%llu avg_frame=%llu us\n",
                         static_cast<unsigned long long>(g_vsync_flips),
                         static_cast<unsigned long long>(avg_us));
                }
                g_fb_back_idx = target_idx ^ 1u;
            }
        }
    }
    if (g_fb_lock) kpi_IOLockUnlock(g_fb_lock);

    st->completed_ticket = st->ticket;
    st->completed_slots[st->ticket & 15u] = st->ticket;
    ++st->presentations;
    return kIOReturnSuccess;
}

IOReturn mfb_uc_externalMethod(void *self, uint32_t selector, IOExternalMethodArguments *args,
                               IOExternalMethodDispatch *, OSObject *, void *) noexcept {
    if (!args) return kIOReturnBadArgument;
    auto *st = uc_state(self);
    if (!st->lock) return kIOReturnNotOpen;
    kpi_IOLockLock(st->lock);
    if (st->closed) {
        kpi_IOLockUnlock(st->lock);
        return kIOReturnNotOpen;
    }

    if (selector < 128u && !(st->logged_mask[selector / 64u] & (1ULL << (selector % 64u)))) {
        st->logged_mask[selector / 64u] |= (1ULL << (selector % 64u));
        klog("[RAVYN-IOMFB] sel=%u sIn=%u sOut=%u stIn=0x%x stOut=0x%x async=%u v0=0x%llx v1=0x%llx\n",
             selector, args->scalarInputCount, args->scalarOutputCount,
             args->structureInputSize, args->structureOutputSize,
             args->asyncWakePort,
             (args->scalarInput && args->scalarInputCount > 0u) ? args->scalarInput[0] : 0ULL,
             (args->scalarInput && args->scalarInputCount > 1u) ? args->scalarInput[1] : 0ULL);
    }

    IOReturn ret = kIOReturnUnsupported;
    switch (selector) {
        case 4u: {  /* SwapBegin */
            if (st->swapping) {
                ret = kIOReturnBusy;
            } else if (!args->scalarOutput || args->scalarOutputCount < 1u) {
                ret = kIOReturnBadArgument;
            } else {
                if (++st->ticket == 0u) {
                    mem_zero(st->completed_slots, sizeof(st->completed_slots));
                    st->completed_ticket = 0u;
                    ++st->ticket;
                }
                st->completed_slots[st->ticket & 15u] = 0u;
                st->swapping = true;
                args->scalarOutput[0] = st->ticket;
                args->scalarOutputCount = 1u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 5u: {  /* SwapSubmit */
            ret = handle_swap_submit(st, static_cast<const uint32_t *>(args->structureInput),
                                     args->structureInputSize);
            break;
        }
        case 6u: {  /* SwapWait / Poll */
            if (!args->scalarInput || args->scalarInputCount < 2u) {
                ret = kIOReturnBadArgument;
            } else {
                const uint32_t req = static_cast<uint32_t>(args->scalarInput[0]);
                const uint64_t mode = args->scalarInput[1];
                if (mode == 0x80000000ULL || mode == 0x80000001ULL) {
                    ret = (st->completed_slots[req & 15u] == req) ? kIOReturnSuccess : kIOReturnNotReady;
                } else {
                    ret = (req == st->completed_ticket) ? kIOReturnSuccess : kIOReturnNotReady;
                }
            }
            break;
        }
        case 7u: {  /* GetID */
            if (!args->scalarOutput || args->scalarOutputCount < 1u) {
                ret = kIOReturnBadArgument;
            } else {
                args->scalarOutput[0] = g_mfb_display_id;
                args->scalarOutputCount = 1u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 8u: {  /* GetDisplaySize */
            if (!args->scalarOutput || args->scalarOutputCount < 2u) {
                ret = kIOReturnBadArgument;
            } else {
                args->scalarOutput[0] = g_fb.width;
                args->scalarOutput[1] = g_fb.height;
                args->scalarOutputCount = 2u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 12u: {  /* RequestPowerChange */
            if (!args->scalarInput || args->scalarInputCount < 1u) {
                ret = kIOReturnBadArgument;
            } else {
                st->powered = (args->scalarInput[0] != 0ULL);
                mbox::blank_screen(!st->powered);
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 13u:  /* EnableStats */
        case 20u:  /* SwapSignal */
        case 30u:  /* EnableDisableDithering */
        case 31u:  /* SetUnderrunColor */
        case 52u:  /* SwapCancel */
        case 53u:  /* SetCanvasSize */
        case 88u:  /* macOS 27 WindowServer display notification/mode hook */
            if (selector == 52u) st->swapping = false;
            ret = kIOReturnSuccess;
            break;
        case 14u:  /* SetFlags */
        case 15u:  /* SetDebugFlags */
        case 57u:  /* GetColorRemapMode */
            if (args->scalarOutput && args->scalarOutputCount >= 1u) {
                args->scalarOutput[0] = 0ULL;
                args->scalarOutputCount = 1u;
            }
            ret = kIOReturnSuccess;
            break;
        case 18u: {  /* IsMainDisplay */
            if (!args->scalarOutput || args->scalarOutputCount < 1u) {
                ret = kIOReturnBadArgument;
            } else {
                args->scalarOutput[0] = 1ULL;
                args->scalarOutputCount = 1u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 28u: {  /* GetDotPitch (16.16 fixed point pixels/mm or DPI) */
            if (!args->scalarOutput || args->scalarOutputCount < 1u) {
                ret = kIOReturnBadArgument;
            } else {
                args->scalarOutput[0] = (96ULL << 16);
                args->scalarOutputCount = 1u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        case 29u: {  /* GetDisplayArea / GetCanvasSize */
            if (!args->structureOutput || args->structureOutputSize < 8u) {
                ret = kIOReturnBadArgument;
            } else {
                auto *out = static_cast<uint32_t *>(args->structureOutput);
                out[0] = g_fb.width;
                out[1] = g_fb.height;
                args->structureOutputSize = 8u;
                ret = kIOReturnSuccess;
            }
            break;
        }
        default:
            ret = kIOReturnUnsupported;
            break;
    }

    kpi_IOLockUnlock(st->lock);
    return ret;
}

IOReturn mfb_newUserClient5(void *self, task_t owning_task, void *security_id, uint32_t type,
                            OSDictionary *properties, IOUserClient **handler) noexcept {
    if (!handler) return kIOReturnBadArgument;
    klog("[RAVYN-IOMFB] newUserClient(type=%u) opening!\n", type);
    void *mem = kpi_IOMallocData(kUcInstanceSize);
    if (!mem) return kIOReturnNoMemory;
    mem_zero(mem, kUcInstanceSize);

    kpi_IOUserClient_ctor(mem, g_mfb_uc_meta.as_meta());
    install_vptr(mem, g_mfb_uc_vptr);
    kpi_OSMetaClass_instanceConstructed(g_mfb_uc_meta.as_meta());

    auto *uc_svc = static_cast<IOService *>(mem);
    if (!mfb_uc_initWithTask4(mem, owning_task, security_id, type, properties) ||
        !kpi_IOService_attach(uc_svc, static_cast<IOService *>(self)) ||
        !kpi_IOService_start(uc_svc, static_cast<IOService *>(self))) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(mem));
        return kIOReturnError;
    }
    *handler = static_cast<IOUserClient *>(mem);
    return kIOReturnSuccess;
}

IOReturn mfb_newUserClient4(void *self, task_t owning_task, void *security_id, uint32_t type,
                            IOUserClient **handler) noexcept {
    return mfb_newUserClient5(self, owning_task, security_id, type, nullptr, handler);
}

void register_timesync_ethernet_stub(IOService *resources) noexcept {
    if (g_eth_if_instance || !resources) return;
    const int krc = kpi_OSKextLoadKextWithIdentifier("com.apple.iokit.IONetworkingFamily");
    const bool has_eth = (krc == 0) &&
                         (*reinterpret_cast<const volatile uint64_t *>(&kpi_gMetaClass_IOEthernetInterface) != 0ULL);
    if (!has_eth) {
        klog("[RAVYN-ETH] IONetworkingFamily load rc=0x%x (skipping stub)\n", krc);
        return;
    }

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool ok = g_eth_ctrl_meta.init("RavynPi5EtherCtrl", &kpi_gMetaClass_IOService,
                                         kProvInstanceSize, alloc_null) &&
                    g_eth_if_meta.init("RavynPi5EthernetStub", &kpi_gMetaClass_IOEthernetInterface,
                                       kEthInstanceSize, alloc_null);
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!ok) return;

    g_eth_ctrl_vptr = clone_vtable(kpi_vtable_IOService, kpi::kVtableSlotsIOService);
    g_eth_if_vptr = clone_vtable(kpi_vtable_IOEthernetInterface, kpi::kVtableSlotsIOEthernetInterface);
    g_eth_ctrl_instance = kpi_IOMallocData(kProvInstanceSize);
    g_eth_if_instance = kpi_IOMallocData(kEthInstanceSize);
    if (!g_eth_ctrl_vptr || !g_eth_if_vptr || !g_eth_ctrl_instance || !g_eth_if_instance) return;

    uint8_t mac[6] = {};
    OSData *mac_data = mbox::get_board_mac(mac) ? kpi_OSData_withBytes(mac, 6u) : nullptr;

    mem_zero(g_eth_ctrl_instance, kProvInstanceSize);
    set_vslot(g_eth_ctrl_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_eth_ctrl_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_eth_ctrl_vptr, kpi::kSlotGetMetaClass, eth_ctrl_getMetaClass);
    auto *ctrl = static_cast<IOService *>(g_eth_ctrl_instance);
    kpi_IOService_ctor(ctrl, g_eth_ctrl_meta.as_meta());
    install_vptr(ctrl, g_eth_ctrl_vptr);
    kpi_OSMetaClass_instanceConstructed(g_eth_ctrl_meta.as_meta());
    if (!kpi_IOService_init(ctrl, nullptr)) return;
    kpi_IORegistryEntry_setName(ctrl, "ethernet", nullptr);
    kpi_IORegistryEntry_setPropStr(ctrl, "IOClass", "RavynPi5EtherCtrl");
    if (mac_data) kpi_IORegistryEntry_setPropObj(ctrl, "IOMACAddress", reinterpret_cast<OSObject *>(mac_data));
    kpi_IORegistryEntry_setPropBool(ctrl, "IOBuiltin", true);
    kpi_IORegistryEntry_setPropU64(ctrl, "IOLinkStatus", 3ULL, 32u);
    kpi_IORegistryEntry_setPropU64(ctrl, "IOLinkSpeed", 1000000000ULL, 64u);
    if (!kpi_IOService_attach(ctrl, resources)) return;
    kpi_IOService_start(ctrl, resources);
    kpi_IOService_registerService(ctrl, 0u);

    mem_zero(g_eth_if_instance, kEthInstanceSize);
    set_vslot(g_eth_if_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_eth_if_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_eth_if_vptr, kpi::kSlotGetMetaClass, eth_if_getMetaClass);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthIsPrimary, eth_if_isPrimary);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthIsRegistered, eth_if_isRegistered);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthGetController, eth_if_getController);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthGetNamePrefix, eth_if_getNamePrefix);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthGetUnitNumber, eth_if_getUnitNumber);
    set_vslot(g_eth_if_vptr, kpi::kSlotEthGetIfnet, eth_if_getIfnet);
    /* IONetworkInterface::serializeProperties reads the interface's private state (MTU, flags, ...), which a
     * stub that never ran IONetworkInterface::init leaves NULL: any registry dump (system_profiler, ioreg -l)
     * panicked in getMaxTransferUnit. Serialize it like a plain IOService; the values are set as properties. */
    g_eth_if_vptr[kpi::kSlotSerializeProperties] = kpi_vtable_IOService[2u + kpi::kSlotSerializeProperties];
    auto *eth = static_cast<IOService *>(g_eth_if_instance);
    kpi_IOEthernetInterface_ctor(eth, g_eth_if_meta.as_meta());
    install_vptr(eth, g_eth_if_vptr);
    kpi_OSMetaClass_instanceConstructed(g_eth_if_meta.as_meta());
    if (!kpi_IOService_init(eth, nullptr)) return;
    kpi_IORegistryEntry_setName(eth, "en0", nullptr);
    kpi_IORegistryEntry_setPropStr(eth, "IOClass", "RavynPi5EthernetStub");
    kpi_IORegistryEntry_setPropStr(eth, "BSD Name", "en0");
    kpi_IORegistryEntry_setPropU64(eth, "IOInterfaceUnit", 0ULL, 32u);
    kpi_IORegistryEntry_setPropU64(eth, "IOInterfaceType", 6ULL, 32u);
    kpi_IORegistryEntry_setPropU64(eth, "IOMaxTransferUnit", 1500ULL, 32u);
    if (mac_data) {
        kpi_IORegistryEntry_setPropObj(eth, "IOMACAddress", reinterpret_cast<OSObject *>(mac_data));
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(mac_data));
    }
    kpi_IORegistryEntry_setPropBool(eth, "IOBuiltin", true);
    if (!kpi_IOService_attach(eth, ctrl)) return;
    kpi_IOService_start(eth, ctrl);
    kpi_IOService_registerService(eth, 0u);
    klog("[RAVYN-ETH] Registered IOEthernetInterface stub (MAC %02x:%02x:%02x:%02x:%02x:%02x) for "
         "IOTimeSyncClockManager\n",
         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void fb_flip(uint32_t index) noexcept {
    (void)mbox::set_virtual_offset(0u, index * g_fb.height);
}

void register_mobile_framebuffer(IOService *prov) noexcept {
    if (g_mfb_instance || !prov || !g_fb_md) return;
    const int krc = kpi_OSKextLoadKextWithIdentifier("com.apple.iokit.IOMobileGraphicsFamily");
    const bool has_mfb = (krc == 0) &&
                         (*reinterpret_cast<const volatile uint64_t *>(&kpi_gMetaClass_IOMobileFramebufferLegacy) != 0ULL);
    klog("[RAVYN-IOMFB] OSKextLoadKextWithIdentifier(IOMobileGraphicsFamily) rc=0x%x has_mfbl=%u\n",
         krc, has_mfb ? 1u : 0u);
    if (!has_mfb) return;

    g_fb_lock = kpi_IOLockAlloc();
    /* kIOMapWriteCombineCache: Normal non-cacheable. The default for physical memory outside the kernel's RAM is
     * Device-nGnRE, where every store goes out uncached and an unaligned 8-byte store faults. */
    constexpr uint32_t kIOMapWriteCombineCache = 0x400u;
    g_fb_map = kpi_IOMemoryDescriptor_map(g_fb_md, kIOMapWriteCombineCache);
    if (g_fb_map) {
        g_fb_pixels = reinterpret_cast<uint8_t *>(kpi_IOMemoryMap_getVirtualAddress(g_fb_map));
    }

    /* Native path: Apple's IOMobileFramebufferLegacy drives WindowServer; iomfb_pi5 supplies the scanout. */
    uint32_t use_old = 0u;
    (void)kpi_PE_parse_boot_argn("malum_iomfb_old", &use_old, sizeof(use_old));
    if (use_old == 0u && g_fb_pixels) {
        iomfb::Scanout so{};
        so.pixels = g_fb_pixels;
        so.width = g_fb.width;
        so.height = g_fb.height;
        so.stride = g_fb.stride;
        so.frame_bytes = g_fb_frame_bytes ? g_fb_frame_bytes : g_fb.stride * g_fb.height;
        so.double_buffered = g_fb_double_buffered;
        so.flip = fb_flip;
        so.lock = g_fb_lock;
        so.refresh_mhz = (g_has_edid && g_edid_mode.width == g_fb.width && g_edid_mode.height == g_fb.height)
                             ? g_edid_mode.refresh_mhz
                             : 60000u;
        so.width_cm = g_has_edid ? g_edid_mode.width_cm : 0u;
        so.height_cm = g_has_edid ? g_edid_mode.height_cm : 0u;
        so.manufacturer = g_has_edid ? g_edid_mode.manufacturer : "";
        so.product_name = g_has_edid ? g_edid_mode.monitor_name : "";
        so.edid = g_has_edid ? g_edid_block0 : nullptr;
        g_mfb_instance = iomfb::start(prov, so);
        if (g_mfb_instance) return;
        klog("[RAVYN-IOMFB] native framebuffer could not be created; using the user-client path\n");
    }

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    const bool ok = g_mfb_uc_meta.init("IOMobileFramebufferRavynUserClient", &kpi_gMetaClass_IOUserClient,
                                       kUcInstanceSize, alloc_null) &&
                    g_mfb_meta.init("RavynPi5MobileFramebuffer", &kpi_gMetaClass_IOMobileFramebufferLegacy,
                                    kMfbInstanceSize, alloc_null);
    if (mod) kpi_OSMetaClass_postModLoad(mod);
    if (!ok) return;

    g_mfb_uc_vptr = clone_vtable(kpi_vtable_IOUserClient, kpi::kVtableSlotsIOUserClient);
    g_mfb_vptr = clone_vtable(kpi_vtable_IOMobileFramebufferLegacy, kpi::kVtableSlotsIOMobileFramebufferLegacy);
    g_mfb_instance = kpi_IOMallocData(kMfbInstanceSize);
    if (!g_mfb_uc_vptr || !g_mfb_vptr || !g_mfb_instance) return;

    g_mfb_uc_base_dtor = reinterpret_cast<DtorFn>(g_mfb_uc_vptr[kpi::kSlotDtorD1]);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotDtorD1, mfb_uc_dtor_d1);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotDtorD0, mfb_uc_dtor_d0);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotGetMetaClass, mfb_uc_getMetaClass);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotUCInitWithTask4, mfb_uc_initWithTask4);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotUCClientClose, mfb_uc_clientClose);
    set_vslot(g_mfb_uc_vptr, kpi::kSlotUCExternalMethod, mfb_uc_externalMethod);

    mem_zero(g_mfb_instance, kMfbInstanceSize);
    set_vslot(g_mfb_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_mfb_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_mfb_vptr, kpi::kSlotGetMetaClass, mfb_getMetaClass);
    set_vslot(g_mfb_vptr, kpi::kSlotNewUserClient5, mfb_newUserClient5);
    set_vslot(g_mfb_vptr, kpi::kSlotNewUserClient4, mfb_newUserClient4);
    set_vslot(g_mfb_vptr, kpi::kSlotMfbDisplayWidth, mfb_display_width);
    set_vslot(g_mfb_vptr, kpi::kSlotMfbDisplayHeight, mfb_display_height);
    set_vslot(g_mfb_vptr, kpi::kSlotMfbGetDisplaySize, mfb_get_display_size);
    set_vslot(g_mfb_vptr, kpi::kSlotMfbGetFramebufferId, mfb_get_framebuffer_id);

    auto *mfb = static_cast<IOService *>(g_mfb_instance);
    kpi_IOMobileFramebufferLegacy_ctor(mfb, g_mfb_meta.as_meta());
    install_vptr(mfb, g_mfb_vptr);
    kpi_OSMetaClass_instanceConstructed(g_mfb_meta.as_meta());
    if (!kpi_IOService_init(mfb, nullptr)) return;

    /* Populate IOMobileFramebufferLegacy cached width/height fields at +0x1bf0/+0x1bf4 */
    *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(g_mfb_instance) + 0x1bf0u) = g_fb.width;
    *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(g_mfb_instance) + 0x1bf4u) = g_fb.height;

    kpi_IORegistryEntry_setName(mfb, "RavynPi5MobileFramebuffer", nullptr);
    kpi_IORegistryEntry_setPropStr(mfb, "IOName", "display0");
    kpi_IORegistryEntry_setPropStr(mfb, "IOClass", "RavynPi5MobileFramebuffer");
    kpi_IORegistryEntry_setPropStr(mfb, "IOUserClientClass", "IOMobileFramebufferRavynUserClient");
    kpi_IORegistryEntry_setPropStr(mfb, "IOMFBUUID", "52415659-4E50-4935-4449-53504C415930");
    kpi_IORegistryEntry_setPropBool(mfb, "primary", true);
    kpi_IORegistryEntry_setPropBool(mfb, "external", false);
    kpi_IORegistryEntry_setPropBool(mfb, "dfr", false);
    kpi_IORegistryEntry_setPropBool(mfb, "AppleTV", false);
    kpi_IORegistryEntry_setPropBool(mfb, "NormalModeActive", true);
    kpi_IORegistryEntry_setPropU64(mfb, "DisplayWidth", g_fb.width, 32u);
    kpi_IORegistryEntry_setPropU64(mfb, "DisplayHeight", g_fb.height, 32u);
    kpi_IORegistryEntry_setPropU64(mfb, "canvas-width", g_fb.width, 32u);
    kpi_IORegistryEntry_setPropU64(mfb, "canvas-height", g_fb.height, 32u);
    kpi_IORegistryEntry_setPropU64(mfb, "DisplayCount", g_display_count, 32u);
    kpi_IORegistryEntry_setPropBool(mfb, "MalumDoubleBuffered", g_fb_double_buffered);
    if (g_has_edid) {
        kpi_IORegistryEntry_setPropU64(mfb, "DisplayNativeWidth", g_edid_mode.width, 32u);
        kpi_IORegistryEntry_setPropU64(mfb, "DisplayNativeHeight", g_edid_mode.height, 32u);
        kpi_IORegistryEntry_setPropU64(mfb, "DisplayRefreshMHz", g_edid_mode.refresh_mhz, 32u);
        if (OSData *edid_data = kpi_OSData_withBytes(g_edid_block0, sizeof(g_edid_block0))) {
            kpi_IORegistryEntry_setPropObj(mfb, "IODisplayEDID", reinterpret_cast<OSObject *>(edid_data));
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(edid_data));
        }
    }

    if (!kpi_IOService_attach(mfb, prov)) return;
    kpi_IOService_start(mfb, prov);
    g_mfb_display_id = static_cast<uint32_t>(kpi_IORegistryEntry_getRegistryEntryID(mfb));
    if (g_mfb_display_id == 0u) g_mfb_display_id = 1u;
    kpi_IOService_registerService(mfb, 0u);
    klog("[RAVYN-IOMFB] ONLINE! Registered RavynPi5MobileFramebuffer (Legacy %ux%u va=0x%llx id=%u)!\n",
         g_fb.width, g_fb.height, reinterpret_cast<unsigned long long>(g_fb_pixels), g_mfb_display_id);
}

}  // namespace

bool register_display() noexcept {
    if (g_boot_fb) return true;

    IOService *resources = kpi_IOService_getResourceService();
    register_timesync_ethernet_stub(resources);
    g_display_count = mbox::get_num_displays();
    if (mbox::get_edid_block(0u, g_edid_block0) &&
        mbox::parse_edid_preferred_mode(g_edid_block0, g_edid_mode)) {
        g_has_edid = true;
        klog("[PI5-DISP] EDID block 0: mfg=%s name='%s' native=%ux%u@%u.%03uHz (%ux%u cm) displays=%u "
             "fw-id=%d\n",
             g_edid_mode.manufacturer, g_edid_mode.monitor_name[0] ? g_edid_mode.monitor_name : "HDMI",
             g_edid_mode.width, g_edid_mode.height, g_edid_mode.refresh_mhz / 1000u,
             g_edid_mode.refresh_mhz % 1000u, g_edid_mode.width_cm, g_edid_mode.height_cm, g_display_count,
             static_cast<int>(mbox::edid_display_id()));
    } else {
        klog("[PI5-DISP] EDID unavailable (headless or no monitor), displays=%u\n", g_display_count);
    }

    IOService *platform = kpi_IOService_getPlatform();
    if (!platform) {
        klog("[RAVYN-DISP] IOService::getPlatform() returned null\n");
        return false;
    }

    PE_Video vid{};
    const IOReturn kr = kpi_IOPlatformExpert_getConsoleInfo(platform, &vid);
    mbox::FramebufferInfo fbi{};
    // The monitor's native mode when its EDID is known (no scaling), else 1080p, else 1024x768.
    const bool native_ok = g_has_edid && g_edid_mode.width >= 640u && g_edid_mode.width <= 2560u &&
                           g_edid_mode.height >= 480u && g_edid_mode.height <= 1600u;
    if ((native_ok && mbox::alloc_framebuffer(g_edid_mode.width, g_edid_mode.height, 32u, fbi, true)) ||
        mbox::alloc_framebuffer(1920u, 1080u, 32u, fbi, true) ||
        mbox::alloc_framebuffer(1024u, 768u, 32u, fbi, true)) {
        mem_zero(&vid, sizeof(vid));
        vid.v_baseAddr = static_cast<unsigned long>(fbi.phys_addr);
        vid.v_rowBytes = static_cast<unsigned long>(fbi.pitch);
        vid.v_width    = static_cast<unsigned long>(fbi.width);
        vid.v_height   = static_cast<unsigned long>(fbi.height);
        vid.v_depth    = static_cast<unsigned long>(fbi.depth);
        vid.v_display  = 1ul; /* kPEGraphicsMode */
        vid.v_length   = static_cast<unsigned long>(fbi.size);
        kpi_IOPlatformExpert_setConsoleInfo(platform, &vid, 1u);
        g_fb_frame_bytes = fbi.pitch * fbi.height;
        g_fb_double_buffered = (fbi.virtual_height >= fbi.height * 2u) &&
                               (fbi.size >= g_fb_frame_bytes * 2u);
        g_fb_back_idx = g_fb_double_buffered ? 1u : 0u;
        klog("[RAVYN-DISP] VideoCore HDMI FB allocated: pa=0x%llx %ux%u (vh=%u dbl=%u) stride=%u bpp=%u sz=%u\n",
             static_cast<unsigned long long>(fbi.phys_addr), fbi.width, fbi.height,
             fbi.virtual_height, g_fb_double_buffered ? 1u : 0u, fbi.pitch, fbi.depth, fbi.size);
    } else if (kr == kIOReturnSuccess && vid.v_baseAddr != 0ul && vid.v_width != 0ul && vid.v_height != 0ul) {
        g_fb_frame_bytes = static_cast<uint32_t>(vid.v_rowBytes * vid.v_height);
        g_fb_double_buffered = false;
        g_fb_back_idx = 0u;
        klog("[RAVYN-DISP] Headless fallback FB active: pa=0x%lx %lux%lu stride=%lu depth=%lu\n",
             vid.v_baseAddr, vid.v_width, vid.v_height, vid.v_rowBytes, vid.v_depth);
    } else {
        klog("[RAVYN-DISP] No VideoCore HDMI or fallback framebuffer available\n");
        return false;
    }

    void *mod = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!g_prov_meta.init("RavynPi5Display", &kpi_gMetaClass_IOService, kProvInstanceSize, alloc_null)) {
        if (mod) kpi_OSMetaClass_postModLoad(mod);
        klog("[RAVYN-DISP] failed to init RavynPi5Display OSMetaClass\n");
        return false;
    }
    if (mod) kpi_OSMetaClass_postModLoad(mod);

    g_prov_vptr = clone_vtable(kpi_vtable_IOService, kpi::kVtableSlotsIOService);
    g_prov_instance = kpi_IOMallocData(kProvInstanceSize);
    if (!g_prov_vptr || !g_prov_instance) return false;

    mem_zero(g_prov_instance, kProvInstanceSize);
    set_vslot(g_prov_vptr, kpi::kSlotDtorD1, dtor_noop);
    set_vslot(g_prov_vptr, kpi::kSlotDtorD0, dtor_noop);
    set_vslot(g_prov_vptr, kpi::kSlotGetMetaClass, prov_getMetaClass);

    auto *prov = static_cast<IOService *>(g_prov_instance);
    kpi_IOService_ctor(prov, g_prov_meta.as_meta());
    install_vptr(prov, g_prov_vptr);
    kpi_OSMetaClass_instanceConstructed(g_prov_meta.as_meta());

    if (!kpi_IOService_init(prov, nullptr)) return false;
    kpi_IORegistryEntry_setName(prov, "RavynPi5Display", nullptr);
    kpi_IORegistryEntry_setPropStr(prov, "IOClass", "RavynPi5Display");
    kpi_IORegistryEntry_setPropStr(prov, "device_type", "display");
    kpi_IORegistryEntry_setPropU64(prov, "AAPL,boot-display", 1ULL, 32u);
    kpi_IORegistryEntry_setPropU64(prov, "width", vid.v_width, 32u);
    kpi_IORegistryEntry_setPropU64(prov, "height", vid.v_height, 32u);
    kpi_IORegistryEntry_setPropU64(prov, "stride", vid.v_rowBytes, 32u);

    if (!resources || !kpi_IOService_attach(prov, resources)) return false;
    kpi_IOService_start(prov, resources);
    kpi_IOService_registerService(prov, 0u);

    g_fb.phys_addr = static_cast<uint64_t>(vid.v_baseAddr);
    g_fb.width     = static_cast<uint32_t>(vid.v_width);
    g_fb.height    = static_cast<uint32_t>(vid.v_height);
    g_fb.stride    = static_cast<uint32_t>(vid.v_rowBytes);
    g_fb.size      = static_cast<uint32_t>(vid.v_length ? vid.v_length : (vid.v_rowBytes * vid.v_height));
    g_fb_md        = kpi_IOMemoryDescriptor_withPhysicalAddress(g_fb.phys_addr, g_fb.size, kIODirectionInOut);

    /* Register IOMobileFramebuffer (WindowServer / SkyLight / QuartzCore scanout) */
    register_mobile_framebuffer(prov);

    /* Also attach Apple's built-in IOBootFramebuffer */
    IOService *fb = kpi_IOBootFramebuffer_alloc(&kpi_gMetaClass_IOBootFramebuffer);
    if (fb && kpi_IOService_init(fb, nullptr) && kpi_IOService_attach(fb, prov)) {
        int32_t score = 0;
        if (kpi_IOBootFramebuffer_probe(fb, prov, &score) && vcall<bool>(fb, kpi::kSlotStart, prov)) {
            kpi_IOService_registerService(fb, 0u);
            g_boot_fb = fb;
            klog("[RAVYN-DISP] ONLINE! IOBootFramebuffer attached to %lux%lu HDMI/fallback FB @ 0x%llx!\n",
                 vid.v_width, vid.v_height, static_cast<unsigned long long>(g_fb.phys_addr));
        } else {
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(fb));
        }
    }
    return g_mfb_instance != nullptr || g_boot_fb != nullptr;
}

const FramebufferDesc &active_fb() noexcept { return g_fb; }

IOMemoryDescriptor *retain_fb_memory() noexcept {
    if (!g_fb_md) return nullptr;
    kpi_OSObject_retain(reinterpret_cast<const OSObject *>(g_fb_md));
    return g_fb_md;
}

}  // namespace ravyn::display
