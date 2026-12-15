/* Project Malum — libdrm-xnu (see malum_drm_xnu.h).
 *
 * Kernel interface: RavynV3DAccelerator user client (malum-kext/malum_v3d_service.cpp)
 *   sel 0 GET_INFO   structOut DeviceInfo
 *   sel 2 CREATE_BO  scalarIn size -> scalarOut handle, gpuVa, alignedSize
 *   sel 3 FREE_BO    scalarIn handle
 *   sel 4 SUBMIT_TFU structIn TfuJobReq -> scalarOut elapsedUs   (synchronous)
 *   sel 5 SUBMIT_CL  structIn ClJobReq  -> scalarOut elapsedUs   (synchronous)
 *   sel 6 SUBMIT_CSD structIn CsdJobReq -> scalarOut elapsedUs   (synchronous)
 *   clientMemoryForType(type = BO handle) maps the BO zero-copy.
 */
#include "malum_drm_xnu.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <IOKit/IOKitLib.h>
#include <mach/mach.h>

#include "drm-uapi/drm.h"
#include "drm-uapi/v3d_drm.h"

/* ---- kernel ABI (must match malum-kext/v3d71_hw.hpp) ---- */
enum {
    kSelGetInfo = 0,
    kSelCreateBo = 2,
    kSelFreeBo = 3,
    kSelSubmitTfu = 4,
    kSelSubmitCl = 5,
    kSelSubmitCsd = 6,
    kSelCacheSync = 7, /* clean + invalidate one BO's CPU cache lines */
};

struct KDeviceInfo {
    uint32_t hub_ident0, hub_ident1, hub_ident2, hub_ident3;
    uint32_t core_ident0, core_ident1, core_ident2;
    uint32_t ver, iprev, total_qpus, va_width, pa_width, board_rev;
    uint32_t arm_cur_hz, arm_meas_hz, arm_max_hz, v3d_cur_hz, v3d_meas_hz, v3d_max_hz;
    uint32_t temp_millic, throttled, self_test_pass, self_test_mbps, csd_self_test_pass, csd_gflops_x10;
    uint32_t fb_blit_avg_us;
    uint64_t fb_blits, tfu_jobs, cl_jobs, csd_jobs;
};
struct KTfuJobReq {
    uint32_t icfg, iia, iis, ica, iua, ioa, ios, ioc;
    uint32_t coef[4];
};
struct KClJobReq {
    uint32_t bcl_start, bcl_end, rcl_start, rcl_end, qma, qms, qts;
};
struct KCsdJobReq {
    uint32_t cfg[7];
    uint32_t cfg7;
};

/* ---- device + buffer-object table ---- */
#define BO_SLOTS 16384u /* power of two */
struct bo {
    uint32_t handle; /* 0 = empty slot */
    uint32_t gpu_va;
    uint32_t size;
    void *map;
    size_t map_len;
};

static struct {
    pthread_mutex_t lock;
    int fd;      /* read end of a private pipe: the token Mesa holds as its "DRM fd" */
    int fd_peer; /* write end, kept open so the token never reads EOF */
    dev_t tok_dev;
    ino_t tok_ino;
    io_connect_t conn;
    struct KDeviceInfo info;
    uint32_t next_syncobj;
    unsigned opens; /* malum_drm_open calls not yet closed: every user shares one connection and its BOs,
                       so only the last close may free them */
    struct bo bos[BO_SLOTS];
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .fd_peer = -1};

/* Mesa dup()s the fd it is given (v3d winsys: os_dupfd_cloexec), so match by the pipe's identity. */
static int is_ours(int fd) {
    if (g.fd < 0 || fd < 0) return 0;
    if (fd == g.fd) return 1;
    struct stat st;
    return fstat(fd, &st) == 0 && st.st_dev == g.tok_dev && st.st_ino == g.tok_ino;
}

static struct bo *bo_find(uint32_t handle, int create) {
    if (handle == 0) return NULL;
    for (uint32_t i = 0; i < BO_SLOTS; i++) {
        struct bo *b = &g.bos[(handle * 2654435761u + i) & (BO_SLOTS - 1)];
        if (b->handle == handle) return b;
        if (b->handle == 0) {
            if (!create) return NULL;
            memset(b, 0, sizeof(*b));
            b->handle = handle;
            return b;
        }
    }
    return NULL;
}

/* Remove with backward-shift so later probes still find their entries. */
static void bo_remove(struct bo *b) {
    uint32_t i = (uint32_t)(b - g.bos);
    memset(b, 0, sizeof(*b));
    for (uint32_t j = (i + 1) & (BO_SLOTS - 1); g.bos[j].handle != 0; j = (j + 1) & (BO_SLOTS - 1)) {
        struct bo tmp = g.bos[j];
        memset(&g.bos[j], 0, sizeof(g.bos[j]));
        struct bo *dst = bo_find(tmp.handle, 1);
        *dst = tmp;
    }
}

static int fail(int e) {
    errno = e;
    return -1;
}

int malum_drm_open(void) {
    pthread_mutex_lock(&g.lock);
    if (g.fd >= 0) {
        int fd = g.fd;
        g.opens++;
        pthread_mutex_unlock(&g.lock);
        return fd;
    }
    io_service_t svc =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("RavynV3DAccelerator"));
    if (!svc) {
        pthread_mutex_unlock(&g.lock);
        return fail(ENODEV);
    }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &g.conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        pthread_mutex_unlock(&g.lock);
        return fail(EACCES);
    }
    size_t sz = sizeof(g.info);
    memset(&g.info, 0, sz);
    if (IOConnectCallStructMethod(g.conn, kSelGetInfo, NULL, 0, &g.info, &sz) != KERN_SUCCESS) {
        IOServiceClose(g.conn);
        g.conn = 0;
        pthread_mutex_unlock(&g.lock);
        return fail(EIO);
    }
    int p[2];
    struct stat st;
    if (pipe(p) != 0 || fstat(p[0], &st) != 0) {
        IOServiceClose(g.conn);
        g.conn = 0;
        pthread_mutex_unlock(&g.lock);
        return fail(EMFILE);
    }
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    g.fd = p[0];
    g.fd_peer = p[1];
    g.tok_dev = st.st_dev;
    g.tok_ino = st.st_ino;
    g.next_syncobj = 1;
    g.opens = 1;
    int fd = g.fd;
    pthread_mutex_unlock(&g.lock);
    return fd;
}

void malum_drm_close(int fd) {
    pthread_mutex_lock(&g.lock);
    if (is_ours(fd) && g.opens > 1) {
        g.opens--;
    } else if (is_ours(fd)) {
        g.opens = 0;
        for (uint32_t i = 0; i < BO_SLOTS; i++) {
            struct bo *b = &g.bos[i];
            if (!b->handle) continue;
            if (b->map)
                IOConnectUnmapMemory64(g.conn, b->handle, mach_task_self(), (mach_vm_address_t)b->map);
            uint64_t h = b->handle;
            IOConnectCallScalarMethod(g.conn, kSelFreeBo, &h, 1, NULL, NULL);
            memset(b, 0, sizeof(*b));
        }
        IOServiceClose(g.conn);
        g.conn = 0;
        close(g.fd);
        close(g.fd_peer);
        g.fd = g.fd_peer = -1;
    }
    pthread_mutex_unlock(&g.lock);
}

/* MMAP_BO hands out offset = handle << 16; malum_drm_mmap() turns it back into a handle. */
/* CPU cache mode of mapped BOs, as IOKit map options: 0x300 kIOMapCopybackCache (Normal cacheable) or 0x400
 * kIOMapWriteCombineCache (Normal non-cacheable). V3D does not snoop the CPU caches, and Mesa reads back what the GPU wrote
 * without any cache maintenance, so a cacheable mapping returns stale lines (a triangle that is missing or half there);
 * the default is Device memory, which faults on Mesa's unaligned NEON stores. */
#ifndef MALUM_BO_CACHE
#define MALUM_BO_CACHE 0x400u
#endif

void *malum_drm_mmap(void *addr, size_t length, int prot, int flags, int fd, uint64_t offset) {
    (void)addr;
    (void)prot;
    (void)flags;
    if (!is_ours(fd)) {
        errno = EBADF;
        return (void *)-1;
    }
    const uint32_t handle = (uint32_t)(offset >> 16);
    pthread_mutex_lock(&g.lock);
    struct bo *b = bo_find(handle, 0);
    if (!b) {
        pthread_mutex_unlock(&g.lock);
        errno = EINVAL;
        return (void *)-1;
    }
    if (!b->map) {
        mach_vm_address_t va = 0;
        mach_vm_size_t vs = 0;
        /* 0x300 = kIOMapCopybackCache: Normal cacheable memory. The default mapping is Device memory, where Mesa's
         * unaligned 16-byte NEON stores fault (SIGBUS, BUS_ADRALN). Same flag the Metal plug-in uses. */
        if (IOConnectMapMemory64(g.conn, handle, mach_task_self(), &va, &vs,
                                 kIOMapAnywhere | MALUM_BO_CACHE) != KERN_SUCCESS) {
            pthread_mutex_unlock(&g.lock);
            errno = ENOMEM;
            return (void *)-1;
        }
        b->map = (void *)va;
        b->map_len = (size_t)vs;
    }
    void *p = (length <= b->map_len) ? b->map : (void *)-1;
    pthread_mutex_unlock(&g.lock);
    if (p == (void *)-1) errno = EINVAL;
    return p;
}

/* The mapping lives as long as the BO (GEM_CLOSE unmaps); Mesa keeps BO maps for the BO's lifetime. */
int malum_drm_munmap(void *addr, size_t length) {
    (void)addr;
    (void)length;
    return 0;
}

static int get_param(struct drm_v3d_get_param *p) {
    switch (p->param) {
    case DRM_V3D_PARAM_V3D_HUB_IDENT1:
        p->value = g.info.hub_ident1;
        return 0;
    case DRM_V3D_PARAM_V3D_HUB_IDENT2:
        p->value = g.info.hub_ident2;
        return 0;
    case DRM_V3D_PARAM_V3D_HUB_IDENT3:
        p->value = g.info.hub_ident3;
        return 0;
    case DRM_V3D_PARAM_V3D_CORE0_IDENT0:
        p->value = g.info.core_ident0;
        return 0;
    case DRM_V3D_PARAM_V3D_CORE0_IDENT1:
        p->value = g.info.core_ident1;
        return 0;
    case DRM_V3D_PARAM_V3D_CORE0_IDENT2:
        p->value = g.info.core_ident2;
        return 0;
    case DRM_V3D_PARAM_SUPPORTS_TFU:
    case DRM_V3D_PARAM_SUPPORTS_CSD:
    case DRM_V3D_PARAM_SUPPORTS_CACHE_FLUSH:
        p->value = 1;
        return 0;
    case DRM_V3D_PARAM_SUPPORTS_PERFMON:
    case DRM_V3D_PARAM_SUPPORTS_MULTISYNC_EXT:
    case DRM_V3D_PARAM_SUPPORTS_CPU_QUEUE:
    case DRM_V3D_PARAM_SUPPORTS_SUPER_PAGES:
    case DRM_V3D_PARAM_SUPPORTS_TFU_CCOL:
        p->value = 0;
        return 0;
    default:
        return fail(EINVAL); /* UIFCFG, perf counters, reset counters: not provided */
    }
}

/* BO memory is CPU-cacheable here (Linux maps v3d BOs write-combined) and V3D is not coherent with the
 * ARM caches, so every BO a job references is cleaned + invalidated before the job (CPU writes reach
 * RAM) and after it (CPU reads see GPU writes). Mesa lists those BOs in bo_handles, as Linux requires. */
static void sync_bos(const uint32_t *handles, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        if (!handles[i]) continue;
        uint64_t h = handles[i];
        IOConnectCallScalarMethod(g.conn, kSelCacheSync, &h, 1, NULL, NULL);
    }
}

static int submit(uint32_t sel, const void *req, size_t req_len, const uint32_t *bos, uint32_t bo_count) {
    uint64_t elapsed = 0;
    uint32_t n_out = 1;
    sync_bos(bos, bo_count);
    kern_return_t kr = IOConnectCallMethod(g.conn, sel, NULL, 0, req, req_len, &elapsed, &n_out, NULL, NULL);
    sync_bos(bos, bo_count);
    return kr == KERN_SUCCESS ? 0 : fail(EIO);
}

int drmIoctl(int fd, unsigned long request, void *arg) {
    if (!is_ours(fd)) return fail(EBADF);
    switch (request) {
    case DRM_IOCTL_V3D_GET_PARAM:
        return get_param((struct drm_v3d_get_param *)arg);

    case DRM_IOCTL_V3D_CREATE_BO: {
        struct drm_v3d_create_bo *c = arg;
        uint64_t in = c->size, out[3] = {0};
        uint32_t n_out = 3;
        if (IOConnectCallScalarMethod(g.conn, kSelCreateBo, &in, 1, out, &n_out) != KERN_SUCCESS)
            return fail(ENOMEM);
        pthread_mutex_lock(&g.lock);
        struct bo *b = bo_find((uint32_t)out[0], 1);
        if (b) {
            b->gpu_va = (uint32_t)out[1];
            b->size = (uint32_t)out[2];
        }
        pthread_mutex_unlock(&g.lock);
        if (!b) {
            IOConnectCallScalarMethod(g.conn, kSelFreeBo, &out[0], 1, NULL, NULL);
            return fail(ENOMEM);
        }
        c->handle = (uint32_t)out[0];
        c->offset = (uint32_t)out[1];
        return 0;
    }

    case DRM_IOCTL_V3D_GET_BO_OFFSET: {
        struct drm_v3d_get_bo_offset *o = arg;
        pthread_mutex_lock(&g.lock);
        struct bo *b = bo_find(o->handle, 0);
        if (b) o->offset = b->gpu_va;
        pthread_mutex_unlock(&g.lock);
        return b ? 0 : fail(ENOENT);
    }

    case DRM_IOCTL_V3D_MMAP_BO: {
        struct drm_v3d_mmap_bo *m = arg;
        pthread_mutex_lock(&g.lock);
        struct bo *b = bo_find(m->handle, 0);
        pthread_mutex_unlock(&g.lock);
        if (!b) return fail(ENOENT);
        m->offset = (uint64_t)m->handle << 16;
        return 0;
    }

    case DRM_IOCTL_V3D_WAIT_BO: { /* every submit is synchronous; just make GPU writes visible */
        const struct drm_v3d_wait_bo *w = arg;
        sync_bos(&w->handle, 1);
        return 0;
    }

    case DRM_IOCTL_V3D_SUBMIT_CL: {
        const struct drm_v3d_submit_cl *s = arg;
        if (s->flags & DRM_V3D_SUBMIT_EXTENSION) return fail(EINVAL); /* multisync not advertised */
        struct KClJobReq r = {s->bcl_start, s->bcl_end, s->rcl_start, s->rcl_end, s->qma, s->qms, s->qts};
        return submit(kSelSubmitCl, &r, sizeof(r), (const uint32_t *)(uintptr_t)s->bo_handles,
                      s->bo_handle_count);
    }

    case DRM_IOCTL_V3D_SUBMIT_TFU: {
        const struct drm_v3d_submit_tfu *s = arg;
        struct KTfuJobReq r = {s->icfg, s->iia,     s->iis,
                               s->ica,  s->iua,     s->ioa,
                               s->ios,  s->v71.ioc, {s->coef[0], s->coef[1], s->coef[2], s->coef[3]}};
        return submit(kSelSubmitTfu, &r, sizeof(r), s->bo_handles, 4);
    }

    case DRM_IOCTL_V3D_SUBMIT_CSD: {
        const struct drm_v3d_submit_csd *s = arg;
        struct KCsdJobReq r;
        memcpy(r.cfg, s->cfg, sizeof(r.cfg));
        r.cfg7 = 0; /* V3D 7.1 CSD_QUEUED_CFG7, written as 0 by the Linux driver too */
        return submit(kSelSubmitCsd, &r, sizeof(r), (const uint32_t *)(uintptr_t)s->bo_handles,
                      s->bo_handle_count);
    }

    case DRM_IOCTL_GEM_CLOSE: {
        const struct drm_gem_close *c = arg;
        pthread_mutex_lock(&g.lock);
        struct bo *b = bo_find(c->handle, 0);
        if (b) {
            if (b->map)
                IOConnectUnmapMemory64(g.conn, b->handle, mach_task_self(), (mach_vm_address_t)b->map);
            bo_remove(b);
        }
        pthread_mutex_unlock(&g.lock);
        uint64_t h = c->handle;
        IOConnectCallScalarMethod(g.conn, kSelFreeBo, &h, 1, NULL, NULL);
        return b ? 0 : fail(ENOENT);
    }

    case DRM_IOCTL_SYNCOBJ_CREATE: {
        struct drm_syncobj_create *c = arg;
        pthread_mutex_lock(&g.lock);
        c->handle = g.next_syncobj++;
        pthread_mutex_unlock(&g.lock);
        return 0;
    }
    case DRM_IOCTL_SYNCOBJ_DESTROY:
    case DRM_IOCTL_SYNCOBJ_WAIT:
    case DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT:
    case DRM_IOCTL_SYNCOBJ_RESET:
    case DRM_IOCTL_SYNCOBJ_SIGNAL:
        return 0; /* all work is complete when its submit returns */
    case DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD: {
        struct drm_syncobj_handle *h = arg;
        h->fd = open("/dev/null", O_RDONLY | O_CLOEXEC); /* a "sync file" that polls ready at once */
        return h->fd >= 0 ? 0 : -1;
    }
    case DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE: {
        struct drm_syncobj_handle *h = arg;
        if (!(h->flags & DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE)) {
            pthread_mutex_lock(&g.lock);
            h->handle = g.next_syncobj++;
            pthread_mutex_unlock(&g.lock);
        }
        return 0;
    }
    default:
        return fail(ENOTTY);
    }
}

/* ---- libdrm convenience wrappers ---- */
drmVersionPtr drmGetVersion(int fd) {
    if (!is_ours(fd)) return NULL;
    drmVersionPtr v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->version_major = 1;
    v->version_minor = 3;
    v->name = strdup("v3d");
    v->name_len = 3;
    v->date = strdup("20261209");
    v->date_len = 8;
    v->desc = strdup("Broadcom V3D 7.1 (Malum IOKit)");
    v->desc_len = (int)strlen(v->desc);
    return v;
}
void drmFreeVersion(drmVersionPtr v) {
    if (!v) return;
    free(v->name);
    free(v->date);
    free(v->desc);
    free(v);
}
int drmGetCap(int fd, uint64_t capability, uint64_t *value) {
    if (!is_ours(fd)) return fail(EBADF);
    switch (capability) {
    case DRM_CAP_SYNCOBJ:
        *value = 1;
        return 0;
    case DRM_CAP_SYNCOBJ_TIMELINE:
        *value = 0;
        return 0;
    case DRM_CAP_PRIME:
        *value = 0;
        return 0; /* IOSurface import comes later */
    default:
        return fail(EINVAL);
    }
}

int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle) {
    struct drm_syncobj_create c = {.flags = flags};
    int r = drmIoctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, &c);
    if (r == 0) *handle = c.handle;
    return r;
}
int drmSyncobjDestroy(int fd, uint32_t handle) {
    struct drm_syncobj_destroy d = {.handle = handle};
    return drmIoctl(fd, DRM_IOCTL_SYNCOBJ_DESTROY, &d);
}
int drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd) {
    struct drm_syncobj_handle h = {.handle = handle, .fd = -1};
    int r = drmIoctl(fd, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &h);
    if (r == 0) *obj_fd = h.fd;
    return r;
}
int drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle) {
    struct drm_syncobj_handle h = {.fd = obj_fd};
    int r = drmIoctl(fd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &h);
    if (r == 0) *handle = h.handle;
    return r;
}
int drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd) {
    struct drm_syncobj_handle h = {
        .handle = handle, .fd = sync_file_fd, .flags = DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE};
    return drmIoctl(fd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &h);
}
int drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd) {
    struct drm_syncobj_handle h = {
        .handle = handle, .fd = -1, .flags = DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE};
    int r = drmIoctl(fd, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &h);
    if (r == 0) *sync_file_fd = h.fd;
    return r;
}
int drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
                   uint32_t *first_signaled) {
    (void)handles;
    (void)num_handles;
    (void)timeout_nsec;
    (void)flags;
    if (!is_ours(fd)) return fail(EBADF);
    if (first_signaled) *first_signaled = 0;
    return 0;
}
int drmSyncobjReset(int fd, const uint32_t *handles, uint32_t handle_count) {
    (void)handles;
    (void)handle_count;
    return is_ours(fd) ? 0 : fail(EBADF);
}
int drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t handle_count) {
    (void)handles;
    (void)handle_count;
    return is_ours(fd) ? 0 : fail(EBADF);
}

int drmSyncobjTimelineSignal(int fd, const uint32_t *handles, uint64_t *points, uint32_t handle_count) {
    (void)handles;
    (void)points;
    (void)handle_count;
    return is_ours(fd) ? 0 : fail(EBADF);
}
int drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points, unsigned num_handles,
                           int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled) {
    (void)points;
    return drmSyncobjWait(fd, handles, num_handles, timeout_nsec, flags, first_signaled);
}
int drmSyncobjQuery2(int fd, uint32_t *handles, uint64_t *points, uint32_t handle_count, uint32_t flags) {
    (void)handles;
    (void)flags;
    if (!is_ours(fd)) return fail(EBADF);
    for (uint32_t i = 0; i < handle_count; i++)
        points[i] = 0;
    return 0;
}
int drmSyncobjTransfer(int fd, uint32_t dst_handle, uint64_t dst_point, uint32_t src_handle,
                       uint64_t src_point, uint32_t flags) {
    (void)dst_handle;
    (void)dst_point;
    (void)src_handle;
    (void)src_point;
    (void)flags;
    return is_ours(fd) ? 0 : fail(EBADF);
}

int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd) {
    (void)fd;
    (void)handle;
    (void)flags;
    (void)prime_fd;
    return fail(ENOSYS); /* TODO: IOSurface export */
}
int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle) {
    (void)fd;
    (void)prime_fd;
    (void)handle;
    return fail(ENOSYS); /* TODO: IOSurface import (kernel sel 8) */
}
