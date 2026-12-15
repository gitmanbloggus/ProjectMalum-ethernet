/* libdrm-xnu self-test: drives the V3D through the same calls Mesa's v3d driver makes.
 *   cc -O2 -I. -Iinclude drm_selftest.c malum_drm_xnu.c -framework IOKit -o drm_selftest
 * Prints one PASS/FAIL line per step; exit status 0 only if every step passed. */
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "malum_drm_xnu.h"
#include "drm-uapi/drm.h"
#include "drm-uapi/v3d_drm.h"

static int failures;
static void check(int ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static int create_bo(int fd, uint32_t size, uint32_t *handle, uint32_t *va, void **map) {
    struct drm_v3d_create_bo c = {.size = size};
    if (drmIoctl(fd, DRM_IOCTL_V3D_CREATE_BO, &c)) return -1;
    struct drm_v3d_mmap_bo m = {.handle = c.handle};
    if (drmIoctl(fd, DRM_IOCTL_V3D_MMAP_BO, &m)) return -1;
    *map = malum_drm_mmap(NULL, size, 3, 1, fd, m.offset);
    if (*map == (void *)-1) return -1;
    *handle = c.handle;
    *va = c.offset;
    return 0;
}

int main(void) {
    int fd = malum_drm_open();
    check(fd >= 0, "open RavynV3DAccelerator");
    if (fd < 0) {
        printf("errno %d (%s)\n", errno, strerror(errno));
        return 1;
    }

    drmVersionPtr v = drmGetVersion(fd);
    check(v && strcmp(v->name, "v3d") == 0, "drmGetVersion name == v3d");
    drmFreeVersion(v);

    {
        int fd2 = dup(fd); /* Mesa's v3d winsys works on a dup of the fd it is handed */
        struct drm_v3d_get_param q = {.param = DRM_V3D_PARAM_SUPPORTS_CSD};
        check(fd2 >= 0 && drmIoctl(fd2, DRM_IOCTL_V3D_GET_PARAM, &q) == 0 && q.value == 1,
              "ioctl through a dup()ed fd");
        int other = open("/dev/null", O_RDONLY);
        check(drmIoctl(other, DRM_IOCTL_V3D_GET_PARAM, &q) != 0, "foreign fd refused");
        close(other);
        close(fd2);
    }
    struct drm_v3d_get_param p = {.param = DRM_V3D_PARAM_V3D_CORE0_IDENT0};
    int r = drmIoctl(fd, DRM_IOCTL_V3D_GET_PARAM, &p);
    const uint32_t ident0 = (uint32_t)p.value;
    p.param = DRM_V3D_PARAM_V3D_CORE0_IDENT1;
    r |= drmIoctl(fd, DRM_IOCTL_V3D_GET_PARAM, &p);
    const uint32_t ident1 = (uint32_t)p.value;
    p.param = DRM_V3D_PARAM_V3D_HUB_IDENT3;
    r |= drmIoctl(fd, DRM_IOCTL_V3D_GET_PARAM, &p);
    const uint32_t hub3 = (uint32_t)p.value;
    /* Mesa v3d_device_info.c: ver = 10 * (ident0 >> 24) + (ident1 & 0xf); 71 on BCM2712 */
    const unsigned ver = 10u * (ident0 >> 24) + (ident1 & 0xfu);
    printf("     core_ident0=%08x core_ident1=%08x hub_ident3=%08x -> V3D %u.%u, %u slices x %u QPUs\n",
           ident0, ident1, hub3, ver / 10, ver % 10, (ident1 >> 4) & 0xf, (ident1 >> 8) & 0xf);
    check(r == 0 && (ident0 & 0xffffffu) == 0x443356 /* "V3D" */, "GET_PARAM idents ('V3D' magic)");
    check(ver == 71, "V3D version 7.1");

    p.param = DRM_V3D_PARAM_SUPPORTS_TFU;
    check(drmIoctl(fd, DRM_IOCTL_V3D_GET_PARAM, &p) == 0 && p.value == 1, "SUPPORTS_TFU");

    /* TFU raster -> raster copy, 256x256 RGBA8 (same programming as the kernel boot self-test) */
    enum { W = 256, H = 256, BYTES = W * H * 4 };
    uint32_t sh, sva, dh, dva;
    void *sm, *dm;
    const int bo_ok = create_bo(fd, BYTES, &sh, &sva, &sm) == 0 && create_bo(fd, BYTES, &dh, &dva, &dm) == 0;
    check(bo_ok, "CREATE_BO + MMAP_BO x2");
    if (bo_ok) {
        printf("     src handle %u va 0x%08x map %p | dst handle %u va 0x%08x map %p\n", sh, sva, sm, dh, dva,
               dm);
        uint32_t *s = sm, *d = dm;
        int zero = 1;
        for (int i = 0; i < W * H; i++)
            zero &= d[i] == 0;
        check(zero, "new BO is zero-filled");
        for (int i = 0; i < W * H; i++) {
            s[i] = 0xFF000000u ^ ((uint32_t)i * 2654435761u);
            d[i] = 0xDEADBEEFu;
        }
        struct drm_v3d_get_bo_offset o = {.handle = dh};
        check(drmIoctl(fd, DRM_IOCTL_V3D_GET_BO_OFFSET, &o) == 0 && o.offset == dva, "GET_BO_OFFSET");

        struct drm_v3d_submit_tfu t = {0};
        t.iia = sva;
        t.iis = W;
        t.ioa = dva;
        t.ios = (H << 16) | W;
        t.v71.ioc = (W << 16);
        t.icfg = (101u << 16); /* RASTER RGBA8UI */
        t.bo_handles[0] = dh;
        t.bo_handles[1] = sh;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        const int sr = drmIoctl(fd, DRM_IOCTL_V3D_SUBMIT_TFU, &t);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        check(sr == 0, "SUBMIT_TFU");
        struct drm_v3d_wait_bo w = {.handle = dh, .timeout_ns = 1000000000ull};
        check(drmIoctl(fd, DRM_IOCTL_V3D_WAIT_BO, &w) == 0, "WAIT_BO");
        int bad = 0;
        for (int i = 0; i < W * H; i++)
            bad += d[i] != s[i];
        printf("     %d / %d pixels differ, submit took %ld us\n", bad, W * H,
               (long)((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000));
        check(bad == 0, "TFU copy read back through the CPU mapping");

        uint32_t so = 0;
        check(drmSyncobjCreate(fd, 0, &so) == 0 && so != 0, "drmSyncobjCreate");
        check(drmSyncobjWait(fd, &so, 1, 0, 0, NULL) == 0, "drmSyncobjWait (always signaled)");
        drmSyncobjDestroy(fd, so);

        struct drm_gem_close gc = {.handle = sh};
        check(drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc) == 0, "GEM_CLOSE src");
        gc.handle = dh;
        check(drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc) == 0, "GEM_CLOSE dst");
        o.handle = dh;
        check(drmIoctl(fd, DRM_IOCTL_V3D_GET_BO_OFFSET, &o) != 0, "closed handle is gone");
    }

    /* churn: 2000 create/close cycles exercise the handle table's delete path */
    int churn_ok = 1;
    for (int i = 0; i < 2000 && churn_ok; i++) {
        struct drm_v3d_create_bo c = {.size = 4096};
        if (drmIoctl(fd, DRM_IOCTL_V3D_CREATE_BO, &c)) churn_ok = 0;
        struct drm_gem_close gc = {.handle = c.handle};
        if (churn_ok && drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc)) churn_ok = 0;
    }
    check(churn_ok, "2000 x CREATE_BO/GEM_CLOSE");

    {
        /* a second user in the process (rwa_device_open twice) shares the connection; its close must
         * not free the first one's buffers */
        struct drm_v3d_create_bo c = {.size = 4096};
        int bo_ok = drmIoctl(fd, DRM_IOCTL_V3D_CREATE_BO, &c) == 0;
        int fd2 = malum_drm_open();
        check(fd2 == fd, "second open shares the connection");
        malum_drm_close(fd2);
        struct drm_v3d_mmap_bo m = {.handle = c.handle};
        check(bo_ok && drmIoctl(fd, DRM_IOCTL_V3D_MMAP_BO, &m) == 0,
              "first user's BO survives the second close");
        struct drm_gem_close gc = {.handle = c.handle};
        if (bo_ok) (void)drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc);
    }

    malum_drm_close(fd);
    struct drm_v3d_get_param last = {.param = DRM_V3D_PARAM_SUPPORTS_CSD};
    check(drmIoctl(fd, DRM_IOCTL_V3D_GET_PARAM, &last) != 0, "the last close ends the connection");
    printf("%s: %d failure(s)\n", failures ? "SELFTEST FAILED" : "SELFTEST PASSED", failures);
    return failures ? 1 : 0;
}
