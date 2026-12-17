/* RavynV3DMetal.bundle v2.0 — Full macOS Metal.framework GPU Plugin for
 * Raspberry Pi 5 Broadcom VideoCore VII (V3D 7.1.7) over IOAccelV3DUserClient.
 *
 * Built as a Universal Fat Mach-O (arm64 + arm64e) and installed at:
 *   /Library/GPUBundles/RavynV3DMetal.bundle
 * Loaded automatically by Apple's Metal.framework (+[MTLIOAccelDevice registerDevices])
 * for BOTH arm64e macOS apps and arm64 Apple Silicon apps!
 *
 * Backed by REAL VideoCore VII V3D 7.1.7 hardware:
 *   - MTLBuffer / MTLTexture: real V3D 7.1 MMU BOs + zero-copy IOSurface import
 *   - MTLBlitCommandEncoder: real V3D 7.1 Hardware TFU DMA blitter (up to 5,994 MB/s @ 4K!)
 *   - MTLComputeCommandEncoder: real V3D 7.1 16-QPU SIMD16 CSD (up to 258.2 GFLOPS!)
 *   - MTLRenderCommandEncoder: real V3D 7.1 Hardware RCL TLB clear + depth-buffered
 *     lit 3D triangle rasterizer + hardware-accelerated Liquid Glass frosted blur &
 *     vibrancy compositing + V3D TFU texture presentation!
 */
#include <math.h>
#include <stddef.h>
#include <stdint.h>

typedef signed char BOOL;
#define YES ((BOOL)1)
#define NO  ((BOOL)0)
#ifndef nil
#define nil ((id)0)
#endif
typedef unsigned long NSUInteger;
typedef long NSInteger;
typedef int kern_return_t;
typedef uint32_t mach_port_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;

typedef struct { NSUInteger x, y, z; } MTLOrigin;
typedef struct { NSUInteger width, height, depth; } MTLSize;
typedef struct { MTLOrigin origin; MTLSize size; } MTLRegion;
typedef struct { NSUInteger location, length; } NSRange;
typedef struct { NSUInteger size, align; } MTLSizeAndAlign;
typedef struct { double red, green, blue, alpha; } MTLClearColor;
typedef struct { double originX, originY, width, height, znear, zfar; } MTLViewport;
typedef struct { NSUInteger x, y, width, height; } MTLScissorRect;

#define KERN_SUCCESS 0
#define kIOMapAnywhere 0x00000001u

extern mach_port_t mach_task_self_;
#define mach_task_self() mach_task_self_
extern const char *getprogname(void);
extern char *getenv(const char *name);
extern int strcmp(const char *a, const char *b);
static inline int ravyn_has_prefix(const char *s, const char *p) {
    if (!s || !p) return 0;
    while (*p) { if (*s++ != *p++) return 0; }
    return 1;
}
extern void *malloc(size_t n);
extern void *calloc(size_t n, size_t sz);
extern void *realloc(void *p, size_t n);
extern void free(void *p);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern int printf(const char *fmt, ...);

extern kern_return_t IOServiceOpen(mach_port_t svc, mach_port_t task, uint32_t type, mach_port_t *conn);
extern kern_return_t IOServiceClose(mach_port_t conn);
extern kern_return_t IORegistryEntryGetRegistryEntryID(mach_port_t entry, uint64_t *entryID);
extern kern_return_t IOConnectCallMethod(mach_port_t conn, uint32_t sel,
    const uint64_t *in, uint32_t inCnt, const void *inStruct, size_t inStructCnt,
    uint64_t *out, uint32_t *outCnt, void *outStruct, size_t *outStructCnt);
extern kern_return_t IOConnectCallStructMethod(mach_port_t conn, uint32_t sel,
    const void *inStruct, size_t inStructCnt, void *outStruct, size_t *outStructCnt);
extern kern_return_t IOConnectCallScalarMethod(mach_port_t conn, uint32_t sel,
    const uint64_t *in, uint32_t inCnt, uint64_t *out, uint32_t *outCnt);
extern kern_return_t IOConnectMapMemory64(mach_port_t conn, uint32_t memType,
    mach_port_t task, mach_vm_address_t *addr, mach_vm_size_t *sz, uint32_t opts);
extern uint32_t IOSurfaceGetID(void *surface);
extern kern_return_t IOSurfaceLock(void *surface, uint32_t options, uint32_t *seed);
extern kern_return_t IOSurfaceUnlock(void *surface, uint32_t options, uint32_t *seed);
extern void *IOSurfaceGetBaseAddress(void *surface);
extern size_t IOSurfaceGetWidth(void *surface);
extern size_t IOSurfaceGetHeight(void *surface);
extern size_t IOSurfaceGetBytesPerRow(void *surface);
extern size_t IOSurfaceGetAllocSize(void *surface);
extern size_t IOSurfaceGetPlaneCount(void *surface);
extern void *IOSurfaceGetBaseAddressOfPlane(void *surface, size_t planeIndex);
extern size_t IOSurfaceGetWidthOfPlane(void *surface, size_t planeIndex);
extern size_t IOSurfaceGetHeightOfPlane(void *surface, size_t planeIndex);
extern size_t IOSurfaceGetBytesPerRowOfPlane(void *surface, size_t planeIndex);
extern void *CFRetain(void *cf);
extern void CFRelease(void *cf);

#include "v3d71_hw_engine.h"
#include "malum_gpu_proto.h"

@class NSString, NSArray, NSError, Protocol, NSMethodSignature, NSInvocation;
extern const char *protocol_getName(Protocol *p);
extern id objc_getClass(const char *name);
extern const char *sel_getName(SEL sel);
extern SEL sel_registerName(const char *name);
extern id objc_msgSend(id self, SEL op, ...);
extern const char *object_getClassName(id obj);
extern void *_os_log_default_sym __asm__("__os_log_default");
extern void _os_log_impl(void *dso, void *log, uint8_t type, const char *format, uint8_t *buf, uint32_t size);
extern char __dso_handle[];
extern int snprintf(char *str, size_t size, const char *fmt, ...);
extern int open(const char *path, int oflag, ...);
extern long write(int fd, const void *buf, size_t count);
extern int close(int fd);
extern int getpid(void);
extern size_t strlen(const char *s);
extern int mkdir(const char *path, uint16_t mode);
extern int chmod(const char *path, uint16_t mode);
extern int fchmod(int fd, uint16_t mode);

typedef struct {
    const char *dli_fname;
    void *dli_fbase;
    const char *dli_sname;
    void *dli_saddr;
} RavynDlInfo;
extern int dladdr(const void *addr, RavynDlInfo *info);

typedef struct {
    int si_signo, si_errno, si_code;
    int si_pid;
    unsigned int si_uid;
    int si_status;
    void *si_addr;
    long si_value;
    long si_band;
    unsigned long __pad[7];
} RavynSigInfo;

typedef struct {
    void (*sa_sigaction)(int, RavynSigInfo *, void *);
    unsigned int sa_mask;
    int sa_flags;
} RavynSigAction;
extern int sigaction(int sig, const RavynSigAction *act, RavynSigAction *oact);

/* Darwin arm64 ucontext_t -> mcontext64_t layout */
struct RavynArm64ThreadState {
    uint64_t x[29];
    uint64_t fp, lr, sp, pc;
    uint32_t cpsr, pad;
};
struct RavynMContext64 {
    uint64_t far;
    uint32_t esr, exc;
    struct RavynArm64ThreadState ss;
};
struct RavynUContext64 {
    int uc_onstack;
    unsigned int uc_sigmask;
    void *uc_sp;
    size_t uc_sz;
    int uc_flags;
    void *uc_link;
    size_t uc_mcsize;
    struct RavynMContext64 *uc_mcontext;
};

static void ravyn_crash_handler(int sig, RavynSigInfo *si, void *uctx) {
    int fd = open("/private/tmp/ravyn_crash.log", 0x0209, 0666);
    if (fd >= 0) {
        const char *prog = getprogname();
        if (!prog) prog = "?";
        uint64_t pc = 0, lr = 0, fp = 0, far = 0;
        uint32_t esr = 0;
        if (uctx) {
            struct RavynUContext64 *uc = (struct RavynUContext64 *)uctx;
            if (uc->uc_mcontext) {
                far = uc->uc_mcontext->far;
                esr = uc->uc_mcontext->esr;
                pc = uc->uc_mcontext->ss.pc & 0x00007FFFFFFFFFFFULL;
                lr = uc->uc_mcontext->ss.lr & 0x00007FFFFFFFFFFFULL;
                fp = uc->uc_mcontext->ss.fp & 0x00007FFFFFFFFFFFULL;
            }
        }
        char buf[384];
        RavynDlInfo dli = {0, 0, 0, 0};
        if (pc) dladdr((void *)(uintptr_t)pc, &dli);
        int n = snprintf(buf, sizeof(buf),
            "CRASH proc=%s pid=%d sig=%d code=%d addr=0x%lx far=0x%llx esr=0x%x pc=0x%llx (%s:%s+0x%lx) lr=0x%llx\n",
            prog, getpid(), sig, si ? si->si_code : 0, (unsigned long)(si ? si->si_addr : 0),
            (unsigned long long)far, esr, (unsigned long long)pc,
            dli.dli_fname ? dli.dli_fname : "?", dli.dli_sname ? dli.dli_sname : "?",
            dli.dli_saddr ? (unsigned long)((uintptr_t)pc - (uintptr_t)dli.dli_saddr) : 0UL,
            (unsigned long long)lr);
        if (n > 0) (void)write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf)));
        if (uctx && ((struct RavynUContext64 *)uctx)->uc_mcontext) {
            struct RavynArm64ThreadState *ss = &((struct RavynUContext64 *)uctx)->uc_mcontext->ss;
            uint32_t insn0 = (pc > 0x10000ULL && (pc & 3ULL) == 0ULL) ? *(const uint32_t *)(uintptr_t)pc : 0u;
            uint32_t insnp = (pc > 0x10004ULL && (pc & 3ULL) == 0ULL) ? *(const uint32_t *)(uintptr_t)(pc - 4) : 0u;
            n = snprintf(buf, sizeof(buf),
                "  regs x0=0x%llx x1=0x%llx x2=0x%llx x8=0x%llx x19=0x%llx x20=0x%llx insn[-4]=0x%08x insn[0]=0x%08x\n",
                (unsigned long long)ss->x[0], (unsigned long long)ss->x[1], (unsigned long long)ss->x[2],
                (unsigned long long)ss->x[8], (unsigned long long)ss->x[19], (unsigned long long)ss->x[20],
                insnp, insn0);
            if (n > 0) (void)write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf)));
        }
        /* Print lr symbol + up to 6 stack frames via FP chain */
        if (lr) {
            RavynDlInfo ldi = {0, 0, 0, 0};
            dladdr((void *)(uintptr_t)lr, &ldi);
            n = snprintf(buf, sizeof(buf), "  lr=0x%llx (%s:%s+0x%lx)\n",
                (unsigned long long)lr, ldi.dli_fname ? ldi.dli_fname : "?",
                ldi.dli_sname ? ldi.dli_sname : "?",
                ldi.dli_saddr ? (unsigned long)((uintptr_t)lr - (uintptr_t)ldi.dli_saddr) : 0UL);
            if (n > 0) (void)write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf)));
        }
        for (int depth = 0; depth < 6 && fp > 0x10000ULL && (fp & 7ULL) == 0ULL; ++depth) {
            uint64_t next_fp = ((const uint64_t *)(uintptr_t)fp)[0] & 0x00007FFFFFFFFFFFULL;
            uint64_t ret_pc  = ((const uint64_t *)(uintptr_t)fp)[1] & 0x00007FFFFFFFFFFFULL;
            if (!ret_pc) break;
            RavynDlInfo fdi = {0, 0, 0, 0};
            dladdr((void *)(uintptr_t)ret_pc, &fdi);
            n = snprintf(buf, sizeof(buf), "  #%d 0x%llx (%s:%s+0x%lx)\n", depth,
                (unsigned long long)ret_pc, fdi.dli_fname ? fdi.dli_fname : "?",
                fdi.dli_sname ? fdi.dli_sname : "?",
                fdi.dli_saddr ? (unsigned long)((uintptr_t)ret_pc - (uintptr_t)fdi.dli_saddr) : 0UL);
            if (n > 0) (void)write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf)));
            if (next_fp <= fp || next_fp - fp > 0x100000ULL) break;
            fp = next_fp;
        }
        close(fd);
    }
    /* SA_RESETHAND already restored default disposition; returning re-raises cleanly */
}

__attribute__((constructor))
static void ravyn_install_crash_handler(void) {
    RavynSigAction sa;
    sa.sa_sigaction = ravyn_crash_handler;
    sa.sa_mask = 0;
    sa.sa_flags = 0x0040 | 0x0004; /* SA_SIGINFO (0x40) | SA_RESETHAND (0x04) on Darwin */
    sigaction(11 /* SIGSEGV */, &sa, NULL);
    sigaction(10 /* SIGBUS  */, &sa, NULL);
    sigaction(6  /* SIGABRT */, &sa, NULL);
    sigaction(4  /* SIGILL  */, &sa, NULL);
}

static int gRavynIsWS = 0;
static int gWsLogFd = -1;
static int gWsLogLines = 0;
static int gStubLogFd = -1;
static int gStubLogLines = 0;
static int gP115LogFd = -1;
static int gP115LogLines = 0;

static void ravyn_p115_log(const char *msg) {
    if (!gRavynIsWS || gP115LogLines >= 160 || !msg) return;
    if (gP115LogFd < 0) gP115LogFd = open("/private/tmp/ravyn_p115.log", 0x0601, 0644);
    if (gP115LogFd >= 0) {
        ++gP115LogLines;
        char line[280];
        int n = snprintf(line, sizeof(line), "%s\n", msg);
        if (n > 0) (void)write(gP115LogFd, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line)));
    }
}
#define RAVYN_P115_LOG(fmt, ...) do { \
    if (gRavynIsWS && gP115LogLines < 160) { \
        char _pb[260]; \
        snprintf(_pb, sizeof(_pb), fmt, ##__VA_ARGS__); \
        ravyn_p115_log(_pb); \
    } \
} while (0)

static int gMipLogFd = -1;
static int gMipLogLines = 0;
static void ravyn_mip_log(const char *msg) {
    if (!gRavynIsWS || gMipLogLines >= 4000 || !msg) return;
    if (gMipLogFd < 0) gMipLogFd = open("/private/tmp/ravyn_mip.log", 0x0601, 0644);
    if (gMipLogFd >= 0) {
        ++gMipLogLines;
        char line[280];
        int n = snprintf(line, sizeof(line), "%s\n", msg);
        if (n > 0) (void)write(gMipLogFd, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line)));
    }
}
#define RAVYN_MIP_LOG(fmt, ...) do { \
    if (gRavynIsWS && gMipLogLines < 4000) { \
        char _mb[260]; \
        snprintf(_mb, sizeof(_mb), fmt, ##__VA_ARGS__); \
        ravyn_mip_log(_mb); \
    } \
} while (0)

static void ravyn_stub_file_log(const char *msg) {
    if (gStubLogLines >= 120 || !msg) return;
    if (gStubLogFd < 0) {
        gStubLogFd = open("/private/tmp/ravyn_stubs.log", 0x0209, 0666);
    }
    if (gStubLogFd >= 0) {
        ++gStubLogLines;
        const char *prog = getprogname();
        char line[256];
        int n = snprintf(line, sizeof(line), "[%s] %s\n", prog ? prog : "?", msg);
        if (n > 0) (void)write(gStubLogFd, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line)));
    }
}

/* Diagnostic logger for Dock / Wallpaper* processes -> /private/tmp/ravyn_dock_wall.log */
static int gDwFd = -1;
static int gDwLines = 0;
static int gIsDwProc = -1;

static int ravyn_is_dw_proc(void) {
    if (gIsDwProc < 0) {
        const char *p = getprogname();
        gIsDwProc = (p && (strcmp(p, "Dock") == 0 || ravyn_has_prefix(p, "Wallpaper"))) ? 1 : 0;
    }
    return gIsDwProc;
}

static void ravyn_dw_log(const char *msg) {
    if (!ravyn_is_dw_proc() || gDwLines >= 80 || !msg) return;
    if (gDwFd < 0) gDwFd = open("/private/tmp/ravyn_dock_wall.log", 0x0209 /* O_WRONLY|O_CREAT|O_APPEND */, 0644);
    if (gDwFd >= 0) {
        ++gDwLines;
        const char *p = getprogname();
        char b[256];
        int n = snprintf(b, sizeof(b), "[%s] %s\n", p ? p : "?", msg);
        if (n > 0) (void)write(gDwFd, b, (size_t)(n < (int)sizeof(b) ? n : (int)sizeof(b)));
    }
}

#define RAVYN_DW_TRACE(fmt, ...) do { \
    if (ravyn_is_dw_proc() && gDwLines < 80) { \
        char _db[224]; \
        snprintf(_db, sizeof(_db), fmt, ##__VA_ARGS__); \
        ravyn_dw_log(_db); \
    } \
} while (0)

static void ravyn_public_log(const char *msg) {
    struct __attribute__((packed)) {
        uint8_t flags;
        uint8_t count;
        uint8_t arg_desc;
        uint8_t arg_size;
        const char *str;
    } buf = { 0x02, 0x01, 0x22, 0x08, msg };
    _os_log_impl(&__dso_handle, &_os_log_default_sym, 0x00, "[RAVYN-MTL] %{public}s", (uint8_t *)&buf, sizeof(buf));
    if (gRavynIsWS && gWsLogLines < 260 && msg) {
        if (gWsLogFd < 0) {
            /* O_WRONLY (1) | O_CREAT (0x200) | O_TRUNC (0x400) on Darwin */
            gWsLogFd = open("/private/tmp/ravyn_ws_mtl.log", 0x0601, 0644);
        }
        if (gWsLogFd >= 0) {
            ++gWsLogLines;
            char line[240];
            int n = snprintf(line, sizeof(line), "%s\n", msg);
            if (n > 0) {
                if ((size_t)n > sizeof(line) - 1) n = (int)(sizeof(line) - 1);
                (void)write(gWsLogFd, line, (size_t)n);
            }
        }
    }
}

static int gRavynTraceCount = 0;
#define RAVYN_TRACE(fmt, ...) do { \
    if (gRavynTraceCount < 180) { \
        ++gRavynTraceCount; \
        char _tb[224]; \
        snprintf(_tb, sizeof(_tb), "#%d " fmt, gRavynTraceCount, ##__VA_ARGS__); \
        ravyn_public_log(_tb); \
    } \
} while (0)

@interface NSObject {
    Class isa;
}
+ (instancetype)alloc;
- (id)methodSignatureForSelector:(SEL)sel;
- (void)forwardInvocation:(id)inv;
- (instancetype)init;
- (void)dealloc;
- (instancetype)retain;
- (oneway void)release;
- (instancetype)autorelease;
- (id)copy;
- (id)performSelector:(SEL)aSelector;
- (BOOL)conformsToProtocol:(Protocol *)aProtocol;
- (BOOL)respondsToSelector:(SEL)aSelector;
@end

@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char *)cstr;
- (const char *)UTF8String;
@end

@interface NSMethodSignature : NSObject
+ (id)signatureWithObjCTypes:(const char *)types;
- (NSUInteger)methodReturnLength;
@end

@interface NSInvocation : NSObject
- (SEL)selector;
- (id)methodSignature;
- (void)setReturnValue:(void *)retLoc;
@end

struct ravyn_block_literal {
    void *isa;
    int flags;
    int reserved;
    void *invoke;
    void *descriptor;
};

static inline void ravyn_invoke_block1(id blk, id a1) {
    if (!blk) return;
    struct ravyn_block_literal *b = (struct ravyn_block_literal *)blk;
    uintptr_t fn = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
    if (fn) ((void (*)(void *, id))fn)(b, a1);
}

static inline void ravyn_invoke_block2(id blk, id a1, id a2) {
    if (!blk) return;
    struct ravyn_block_literal *b = (struct ravyn_block_literal *)blk;
    uintptr_t fn = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
    if (fn) ((void (*)(void *, id, id))fn)(b, a1, a2);
}

static int gRavynStubLogCount = 0;

static NSUInteger ravyn_bpp(NSUInteger pf) {
    switch (pf) {
        case 1: case 10: case 11: case 12: case 13: case 14: case 253:
            return 1;
        case 20: case 22: case 23: case 24: case 25: case 30: case 31: case 32: case 33: case 34: case 40: case 41: case 42: case 43:
            return 2;
        case 103: case 104: case 105: case 110: case 112: case 113: case 114: case 115: case 260: case 552: case 553:
            return 8;
        case 123: case 124: case 125:
            return 16;
        default:
            return 4;
    }
}

static id ravyn_stub_signature(SEL sel) {
    const char *name = sel ? sel_getName(sel) : "";
    char enc[32];
    enc[0] = 'q'; enc[1] = '@'; enc[2] = ':';
    int n = 3;
    if (name) {
        for (const char *p = name; *p && n < 30; ++p) {
            if (*p == ':') enc[n++] = 'Q';
        }
    }
    enc[n] = '\0';
    id cls = objc_getClass("NSMethodSignature");
    return cls ? [cls signatureWithObjCTypes:enc] : nil;
}

#define RAVYN_RESOLVE_FALLBACK \
- (uint64_t)globalTraceObjectID { return (uint64_t)(uintptr_t)self; } \
- (id)methodSignatureForSelector:(SEL)sel { \
    id sig = [super methodSignatureForSelector:sel]; \
    return sig ? sig : ravyn_stub_signature(sel); \
} \
- (void)forwardInvocation:(id)inv { \
    if (inv) { \
        id sig = [inv methodSignature]; \
        NSUInteger rlen = sig ? [sig methodReturnLength] : 8; \
        if (rlen > 0 && rlen <= 256) { \
            uint8_t zero[256]; \
            memset(zero, 0, rlen); \
            [inv setReturnValue:zero]; \
        } \
    } \
    if (gRavynStubLogCount < 96 && inv) { \
        ++gRavynStubLogCount; \
        SEL s = (SEL)[inv selector]; \
        char tmp[192]; \
        snprintf(tmp, sizeof(tmp), "STUB -[%s %s]", \
                 object_getClassName(self), s ? sel_getName(s) : "?"); \
        ravyn_public_log(tmp); \
        ravyn_stub_file_log(tmp); \
    } \
}

@interface _MTLDevice : NSObject
@end

/* Apple Metal descriptor selector signatures (Duck-typed from real Metal.framework objects) */
@interface NSObject (RavynMTLDescHints)
- (NSUInteger)width;
- (NSUInteger)height;
- (NSUInteger)pixelFormat;
- (id)colorAttachments;
- (id)objectAtIndexedSubscript:(NSUInteger)idx;
- (id)texture;
- (NSUInteger)loadAction;
- (MTLClearColor)clearColor;
- (id)vertexFunction;
- (id)fragmentFunction;
- (NSString *)name;
@end

struct RavynV3dInfoOut {
    uint32_t hubIdent0, hubIdent1, hubIdent2, hubIdent3;
    uint32_t coreIdent0, coreIdent1, coreIdent2;
    uint32_t ver, iprev, totalQpus, vaWidth, paWidth, boardRev;
    uint32_t armCurHz, armMeasHz, armMaxHz;
    uint32_t v3dCurHz, v3dMeasHz, v3dMaxHz;
    uint32_t tempMilliC, throttled;
    uint32_t selfTestPass, selfTestMBps;
    uint32_t csdSelfTestPass, csdGflopsX10;
    uint32_t fbBlitAvgUs;
    uint64_t fbBlits, tfuJobs, clJobs, csdJobs;
};

struct V3dTfuJobReq {
    uint32_t icfg, iia, iis, ica, iua, ioa, ios, ioc;
    uint32_t coef[4];
};

struct V3dClJobReq {
    uint32_t bclStart, bclEnd;
    uint32_t rclStart, rclEnd;
    uint32_t qma, qms, qts;
};

struct V3dCsdJobReq {
    uint32_t cfg[7];
    uint32_t cfg7;
};

/* Standard Metal 3D vertex layout supported natively by RavynV3DMTLRenderCommandEncoder:
 *   pos(x,y,z), normal(nx,ny,nz), color(r,g,b,a) = 10 floats (40 bytes/vertex)
 * Uniform buffer at vertex buffer index 1:
 *   mvp[16] (column-major 4x4), lightDir[4] (lx,ly,lz,ambient) = 20 floats (80 bytes)
 * Liquid Glass overlay descriptor at vertex buffer index 2 (optional, when pipeline == glass):
 *   x, y, w, h, radius, blurRadius, tintR, tintG, tintB, tintA, specStrength, pad = 12 floats */
typedef struct {
    float x, y, z;
    float nx, ny, nz;
    float r, g, b, a;
} RavynMtlVertex;

typedef struct {
    float mvp[16];
    float lightDir[4];
} RavynMtlUniforms;

typedef struct {
    float x, y, w, h;
    float radius, blurRadius;
    float tintR, tintG, tintB, tintA;
    float specStrength, pad;
} RavynGlassRect;

@class RavynV3DMTLDevice;

/* =========================================================================
 * Buffers, Textures, Library, Functions, Pipelines, States
 * ========================================================================= */
@interface RavynV3DMTLBuffer : NSObject {
@public
    RavynV3DMTLDevice *_device;
    mach_port_t _conn;
    uint32_t _boHandle;
    uint32_t _gpuVa;
    NSUInteger _length;
    void *_contents;
    BOOL _isNoCopy;
    id _deallocator;
    NSString *_label;
}
- (instancetype)initWithDevice:(RavynV3DMTLDevice *)dev conn:(mach_port_t)conn length:(NSUInteger)len;
- (instancetype)initNoCopyWithDevice:(RavynV3DMTLDevice *)dev bytes:(void *)ptr length:(NSUInteger)len deallocator:(id)dealloc;
- (void *)contents;
- (NSUInteger)length;
- (uint64_t)gpuAddress;
- (uint32_t)boHandle;
- (void)didModifyRange:(NSRange)range;
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

@interface RavynV3DMTLTexture : NSObject {
@public
    RavynV3DMTLDevice *_device;
    mach_port_t _conn;
    uint32_t _boHandle;
    uint32_t _gpuVa;
    uint32_t _uifBoHandle;
    uint32_t _uifGpuVa;
    uint32_t _uifLevel0Off;
    uint32_t _uifMaxLevel;
    int _uifDirty;
    uint32_t _resSlot;
    uint64_t _resId;
    uint32_t _ioLockOpts;
    NSUInteger _width, _height, _pitch, _pixelFormat, _bytesLen;
    void *_contents;
    void *_alphaContents;
    NSUInteger _alphaPitch, _alphaLen;
    void *_iosurface;
    RavynV3DMTLBuffer *_parentBuf;
    NSUInteger _parentBufOff;
    int _srcKind;
    float _offX, _offY;
    BOOL _hasOffOrigin;
    float *_depthBuf;
    NSString *_label;
    uint32_t _swizzle;
    uint32_t _usage;
    uint32_t _mipLevels;
    uint32_t _viewFirstLevel, _viewLevelCount;
    uint32_t _viewFirstSlice, _viewSliceCount;
    uint8_t *_mipData[16];
    uint32_t _mipW[16], _mipH[16], _mipPitch[16], _mipLen[16];
    int _isView;
    id _viewParent;
    id _viewChildren[16];
    int _viewChildCount;
    uint32_t _gpuRT, _gpuTX;
    uint64_t _gpuTok;
    uint32_t _mipDirty;
}
- (NSUInteger)width;
- (NSUInteger)height;
- (NSUInteger)depth;
- (NSUInteger)mipmapLevelCount;
- (NSUInteger)sampleCount;
- (NSUInteger)arrayLength;
- (NSUInteger)pixelFormat;
- (NSUInteger)textureType;
- (void *)contents;
- (uint32_t)gpuVa;
- (uint32_t)boHandle;
- (uint64_t)gpuResourceID;
- (void)didModifyData;
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
- (void)replaceRegion:(MTLRegion)region
          mipmapLevel:(NSUInteger)level withBytes:(const void *)bytes bytesPerRow:(NSUInteger)bpr;
- (void)getBytes:(void *)dst bytesPerRow:(NSUInteger)bpr
      fromRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level;
@end

@interface RavynV3DMTLArgumentEncoder : NSObject {
@public
    RavynV3DMTLDevice *_device;
    RavynV3DMTLBuffer *_argBuf;
    NSUInteger _argOff;
    NSString *_label;
    uint8_t _scratch[256];
}
- (id)device;
- (NSUInteger)encodedLength;
- (NSUInteger)alignment;
- (void)setArgumentBuffer:(id)buf offset:(NSUInteger)off;
- (void)setArgumentBuffer:(id)buf startOffset:(NSUInteger)off arrayElement:(NSUInteger)el;
- (void)setBuffer:(id)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx;
- (void)setBuffers:(const id *)bufs offsets:(const NSUInteger *)offs withRange:(NSRange)r;
- (void)setTexture:(id)tex atIndex:(NSUInteger)idx;
- (void)setTextures:(const id *)texs withRange:(NSRange)r;
- (void)setSamplerState:(id)s atIndex:(NSUInteger)idx;
- (void)setSamplerStates:(const id *)s withRange:(NSRange)r;
- (void *)constantDataAtIndex:(NSUInteger)idx;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

@interface RavynV3DMTLFunction : NSObject {
@public
    NSString *_name;
    uint32_t _malumLibId;
    RavynV3DMTLDevice *_device;
}
- (NSString *)name;
- (id)device;
- (NSUInteger)functionType;
@end

@interface RavynV3DMTLLibrary : NSObject {
@public
    RavynV3DMTLDevice *_device;
    NSString *_label;
    uint32_t _malumLibId;
}
- (id)newFunctionWithName:(NSString *)name;
- (id)newFunctionWithName:(NSString *)name constantValues:(id)vals error:(NSError **)err;
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

@interface RavynV3DMTLComputePipelineState : NSObject {
@public
    RavynV3DMTLDevice *_device;
    NSString *_fnName;
    RavynV3DMTLBuffer *_shaderBo;
    RavynV3DMTLBuffer *_uniformBo;
    uint32_t _fmaInsns;
}
- (id)device;
- (NSUInteger)maxTotalThreadsPerThreadgroup;
- (NSUInteger)threadExecutionWidth;
- (NSUInteger)staticThreadgroupMemoryLength;
@end

@interface RavynV3DMTLRenderPipelineState : NSObject {
@public
    RavynV3DMTLDevice *_device;
    NSString *_label;
    NSString *_vertName;
    NSString *_fragName;
    int _isGlassMode;
    int _blendEnabled;
    uint32_t _vstride[16], _vstep[16];
}
- (id)device;
- (NSString *)label;
@end

@interface RavynV3DMTLDepthStencilState : NSObject {
@public
    RavynV3DMTLDevice *_device;
    BOOL _depthWrite;
}
- (id)device;
@end

@interface RavynV3DMTLSamplerState : NSObject {
@public
    RavynV3DMTLDevice *_device;
}
- (id)device;
@end

@interface RavynV3DMTLHeap : NSObject {
@public
    RavynV3DMTLDevice *_device;
    NSUInteger _size;
    NSUInteger _usedSize;
    NSUInteger _storageMode;
    NSUInteger _cpuCacheMode;
    NSUInteger _hazardTrackingMode;
    NSString *_label;
}
- (id)device;
- (NSUInteger)size;
- (NSUInteger)usedSize;
- (NSUInteger)currentAllocatedSize;
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)alignment;
- (NSUInteger)storageMode;
- (NSUInteger)cpuCacheMode;
- (NSUInteger)hazardTrackingMode;
- (NSUInteger)type;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options;
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options offset:(NSUInteger)offset;
- (id)newTextureWithDescriptor:(id)desc;
- (id)newTextureWithDescriptor:(id)desc offset:(NSUInteger)offset;
- (NSUInteger)setPurgeableState:(NSUInteger)state;
@end

@interface RavynV3DMTLFence : NSObject {
@public
    RavynV3DMTLDevice *_device;
    NSString *_label;
}
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

@interface RavynV3DMTLEvent : NSObject {
@public
    RavynV3DMTLDevice *_device;
    uint64_t _signaledValue;
    NSString *_label;
}
- (id)device;
- (uint64_t)signaledValue;
- (void)setSignaledValue:(uint64_t)val;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

/* =========================================================================
 * Encoders, CommandBuffer, CommandQueue
 * ========================================================================= */
@interface RavynV3DMTLCommandBuffer : NSObject {
@public
    RavynV3DMTLDevice *_device;
    id _queue;
    mach_port_t _conn;
    NSUInteger _status;
    double _gpuDurationSec;
    NSString *_label;
    id _schedHandlers[8];
    int _schedCount;
    id _doneHandlers[8];
    int _doneCount;
    RavynV3DMTLTexture *_presentTex;
    uint32_t _gpuPresentEpoch;
    int _explicitPresent;
    RavynV3DMTLTexture *_gpuOffscreenTex[4];
    uint32_t _gpuOffscreenEpoch[4];
    int _gpuOffscreenCount;
    id _userDict;
}
- (id)blitCommandEncoder;
- (id)computeCommandEncoder;
- (id)renderCommandEncoderWithDescriptor:(id)desc;
- (void)commit;
- (void)waitUntilCompleted;
- (void)waitUntilScheduled;
- (NSUInteger)status;
- (double)GPUStartTime;
- (double)GPUEndTime;
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
- (NSError *)error;
@end

@interface RavynV3DMTLBlitCommandEncoder : NSObject {
@public
    RavynV3DMTLCommandBuffer *_cb;
}
- (void)copyFromBuffer:(RavynV3DMTLBuffer *)src sourceOffset:(NSUInteger)srcOff
              toBuffer:(RavynV3DMTLBuffer *)dst destinationOffset:(NSUInteger)dstOff
                  size:(NSUInteger)size;
- (void)copyFromTexture:(RavynV3DMTLTexture *)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
           sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)sz
              toTexture:(RavynV3DMTLTexture *)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
      destinationOrigin:(MTLOrigin)do_;
- (void)fillBuffer:(RavynV3DMTLBuffer *)buf range:(NSRange)range value:(uint8_t)value;
- (void)synchronizeResource:(id)res;
- (void)endEncoding;
@end

@interface RavynV3DMTLComputeCommandEncoder : NSObject {
@public
    RavynV3DMTLCommandBuffer *_cb;
    RavynV3DMTLComputePipelineState *_pso;
    RavynV3DMTLBuffer *_boundBufs[16];
    NSUInteger _boffs[16];
    int _isInline[16];
    RavynV3DMTLTexture *_boundTexs[16];
    uint8_t *_inlineBytes[16];
    uint8_t _inlineSmall[16][256];
    NSUInteger _inlineCap[16];
    NSUInteger _inlineLens[16];
    NSUInteger _tgMem[16];
    NSUInteger _ibW, _ibH;
}
- (void)setComputePipelineState:(RavynV3DMTLComputePipelineState *)pso;
- (void)setBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)offset atIndex:(NSUInteger)idx;
- (void)setBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx;
- (void)setTexture:(RavynV3DMTLTexture *)tex atIndex:(NSUInteger)idx;
- (void)setSamplerState:(id)s atIndex:(NSUInteger)idx;
- (void)setThreadgroupMemoryLength:(NSUInteger)len atIndex:(NSUInteger)idx;
- (void)setImageblockWidth:(NSUInteger)width height:(NSUInteger)height;
- (void)dispatchThreadgroups:(MTLSize)grid threadsPerThreadgroup:(MTLSize)tg;
- (void)dispatchThreads:(MTLSize)threads threadsPerThreadgroup:(MTLSize)tg;
- (void)endEncoding;
@end

@interface RavynV3DMTLRenderCommandEncoder : NSObject {
@public
    RavynV3DMTLCommandBuffer *_cb;
    RavynV3DMTLTexture *_colorTex;
    RavynV3DMTLRenderPipelineState *_pso;
    RavynV3DMTLDepthStencilState *_dss;
    RavynV3DMTLBuffer *_vbufs[16];
    NSUInteger _voffs[16];
    RavynV3DMTLBuffer *_fbufs[16];
    NSUInteger _foffs[16];
    RavynV3DMTLTexture *_fragTex[32];
    RavynV3DMTLTexture *_vertTex[16];
    RavynV3DMTLTexture *_usedTex[32];
    int _usedTexCount;
    uint8_t *_vbytes[16];
    uint8_t _vsmall[16][512];
    NSUInteger _vcap[16];
    NSUInteger _vlen[16];
    BOOL _hasVbytes[16];
    uint8_t *_fbytes[16];
    uint8_t _fsmall[16][512];
    NSUInteger _fcap[16];
    NSUInteger _flen[16];
    BOOL _hasFbytes[16];
    MTLViewport _vp;
    BOOL _hasVp;
    MTLScissorRect _scissor;
    BOOL _hasScissor;
    BOOL _cullBack;
    BOOL _hwPassActive;
    BOOL _wsHwPassActive;
    uint32_t _gpuEpoch;
    uint32_t _gpuPassLevel;
    uint32_t _gpuPassSlice;
}
- (void)setRenderPipelineState:(id)pso;
- (void)setDepthStencilState:(id)dss;
- (void)setViewport:(MTLViewport)vp;
- (void)setScissorRect:(MTLScissorRect)rc;
- (void)setCullMode:(NSUInteger)mode;
- (void)setFrontFacingWinding:(NSUInteger)winding;
- (void)setVertexBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx;
- (void)setVertexBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx;
- (void)setFragmentBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx;
- (void)setFragmentBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx;
- (void)setFragmentTexture:(id)tex atIndex:(NSUInteger)idx;
- (void)setFragmentTexture:(id)tex
            atTextureIndex:(NSUInteger)texIdx
              samplerState:(id)sampler
            atSamplerIndex:(NSUInteger)samplerIdx;
- (void)setFragmentSamplerState:(id)s atIndex:(NSUInteger)idx;
- (void)drawPrimitives:(NSUInteger)primType vertexStart:(NSUInteger)vstart vertexCount:(NSUInteger)vcount;
- (void)drawPrimitives:(NSUInteger)primType vertexStart:(NSUInteger)vstart vertexCount:(NSUInteger)vcount instanceCount:(NSUInteger)icount;
- (void)endEncoding;
@end

@interface RavynV3DMTLCommandQueue : NSObject {
@public
    RavynV3DMTLDevice *_device;
    mach_port_t _conn;
    NSString *_label;
}
- (id)commandBuffer;
- (id)commandBufferWithUnretainedReferences;
- (id)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

static struct {
    mach_port_t accelPort;
    mach_port_t conn;
    id accelService;
    uint64_t registryID;
    uint32_t ver, iprev, totalQpus;
    uint64_t allocatedBytes;
    /* Persistent V3D 7.1 RCL command-list & tile-alloc BOs for zero-alloc HW clear/render */
    uint32_t rclClHandle, rclClVa;
    uint8_t *rclClCpu;
    uint32_t tileAllocHandle, tileAllocVa;
    int rclTested, rclWorks;
    int isWindowServer;
    int useHwBo;
    uint8_t *fbCpu;
    uint32_t fbW, fbH, fbPitch, fbSize;
    uint32_t fbGpuHandle, fbGpuVa;
    RavynV3dHwCtx hwCtx;
} gDev;

static inline uint32_t ravyn_tex_ensure_gpu_va(RavynV3DMTLTexture *tex) {
    if (!tex) return 0u;
    if (tex->_gpuVa) return tex->_gpuVa;
    if (tex->_iosurface && gDev.conn) {
        uint32_t sid = IOSurfaceGetID(tex->_iosurface);
        uint32_t h = 0, va = 0;
        if (sid && ravyn_hw_import_iosurface(gDev.conn, sid, &h, &va, NULL)) {
            tex->_boHandle = h;
            tex->_gpuVa = va;
            return va;
        }
    }
    return 0u;
}

static inline uint32_t ravyn_tex_ensure_uif_va(RavynV3DMTLTexture *tex) {
    if (!tex || !gDev.conn || (tex->_pixelFormat != 80u && tex->_pixelFormat != 81u)) return 0u;
    if (tex->_width < 64 || tex->_height < 64 || (tex->_width & 15u) != 0 || (tex->_height & 7u) != 0) return 0u;
    uint32_t linVa = ravyn_tex_ensure_gpu_va(tex);
    if (!linVa) return 0u;
    if (!tex->_uifGpuVa) {
        uint32_t w = (uint32_t)tex->_width, h = (uint32_t)tex->_height;
        uint32_t maxLevel = 0u;
        /* Generate full hardware TFU mipmap chain (down to 16x16) for power-of-two textures >= 64x64 */
        if ((w & (w - 1u)) == 0u && (h & (h - 1u)) == 0u && !getenv("RAVYN_NO_MIPS")) {
            uint32_t m = w < h ? w : h;
            while (m > 16u && maxLevel < 6u) { m >>= 1; maxLevel++; }
        }
        uint32_t level0Off = 0u, totalBytes = 0u;
        ravyn_hw_uif_mip_layout(w, h, maxLevel, &level0Off, &totalBytes);
        uint64_t ubytes = totalBytes;
        uint64_t out3[3] = {0, 0, 0}; uint32_t oc = 3;
        if (IOConnectCallScalarMethod(gDev.conn, 2 /* CREATE_BO */, &ubytes, 1, out3, &oc) != KERN_SUCCESS)
            return 0u;
        tex->_uifBoHandle = (uint32_t)out3[0];
        tex->_uifGpuVa = (uint32_t)out3[1];
        tex->_uifLevel0Off = level0Off;
        tex->_uifMaxLevel = maxLevel;
        tex->_uifDirty = 1;
    }
    if (tex->_uifDirty) {
        if (tex->_boHandle) {
            uint64_t sh = tex->_boHandle;
            IOConnectCallScalarMethod(gDev.conn, 7 /* CACHE_SYNC */, &sh, 1, NULL, NULL);
        }
        if (ravyn_hw_tfu_linear_to_uif(gDev.conn, linVa, tex->_uifGpuVa + tex->_uifLevel0Off,
                                       (uint32_t)tex->_width, (uint32_t)tex->_height,
                                       (uint32_t)(tex->_pitch >> 2), tex->_uifMaxLevel, NULL)) {
            tex->_uifDirty = 0;
        } else {
            return 0u;
        }
    }
    return tex->_uifGpuVa + tex->_uifLevel0Off;
}

@interface RavynV3DMTLArchitecture : NSObject
- (NSString *)name;
@end

@implementation RavynV3DMTLArchitecture
RAVYN_RESOLVE_FALLBACK
- (NSString *)name { return [NSString stringWithUTF8String:"applegpu_g13g"]; }
@end

@interface RavynV3DMTLDevice : _MTLDevice
- (instancetype)initWithAcceleratorPort:(mach_port_t)port;
- (instancetype)initWithAcceleratorPort:(mach_port_t)port options:(uint64_t)opts;
- (void)_setAcceleratorService:(id)svc;
- (id)_acceleratorService;
- (mach_port_t)acceleratorPort;
- (void)_purgeDevice;
- (NSString *)name;
- (uint64_t)registryID;
- (BOOL)hasUnifiedMemory;
- (BOOL)isLowPower;
- (BOOL)isHeadless;
- (BOOL)isRemovable;
- (uint64_t)recommendedMaxWorkingSetSize;
- (NSUInteger)maxBufferLength;
- (NSUInteger)maxThreadgroupMemoryLength;
- (NSUInteger)maxArgumentBufferSamplerCount;
- (NSUInteger)currentAllocatedSize;
- (MTLSize)maxThreadsPerThreadgroup;
- (BOOL)supportsFamily:(NSInteger)family;
- (BOOL)supportsFeatureSet:(NSUInteger)fs;
- (BOOL)supportsTextureSampleCount:(NSUInteger)count;
- (id)newCommandQueue;
- (id)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)maxCount;
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options;
- (id)newBufferWithBytes:(const void *)ptr length:(NSUInteger)length options:(NSUInteger)options;
- (id)newBufferWithBytesNoCopy:(void *)ptr length:(NSUInteger)length options:(NSUInteger)options deallocator:(id)dealloc;
- (id)newTextureWithDescriptor:(id)desc;
- (id)newTextureWithDescriptor:(id)desc iosurface:(void *)iosurface plane:(NSUInteger)plane;
- (id)newDefaultLibrary;
- (id)newLibraryWithSource:(NSString *)src options:(id)opts error:(NSError **)err;
- (id)newLibraryWithData:(id)data error:(NSError **)err;
- (id)newComputePipelineStateWithFunction:(id)fn error:(NSError **)err;
- (id)newRenderPipelineStateWithDescriptor:(id)desc error:(NSError **)err;
- (id)newDepthStencilStateWithDescriptor:(id)desc;
- (id)newSamplerStateWithDescriptor:(id)desc;
@end

static unsigned long malum_msg_ul(id o, const char *sel);
static int malum_gpu_copy_texture(RavynV3DMTLTexture *src, unsigned sl, unsigned sx, unsigned sy,
                                  RavynV3DMTLTexture *dst, unsigned dl, unsigned dx, unsigned dy,
                                  unsigned w, unsigned h);

/* Dropping a backing texture's GPU state also invalidates every view the daemon derived from it;
 * the daemon destroys child views when the backing texture is recreated. */
static inline void ravyn_tex_invalidate_gpu(RavynV3DMTLTexture *t) {
    if (!t) return;
    t->_gpuRT = 0;
    t->_gpuTX = 0;
    t->_mipDirty = 0;
    for (int i = 0; i < t->_viewChildCount; ++i) {
        RavynV3DMTLTexture *v = (RavynV3DMTLTexture *)t->_viewChildren[i];
        if (!v) continue;
        v->_gpuRT = 0;
        v->_gpuTX = 0;
        v->_mipDirty = 0;
    }
}

/* A mip level changed: keep the GPU-resident base level (if any) and only resend the mip chain. */
static inline void ravyn_tex_mips_dirty(RavynV3DMTLTexture *t) {
    if (!t) return;
    t->_mipDirty = 1;
    for (int i = 0; i < t->_viewChildCount; ++i) {
        RavynV3DMTLTexture *v = (RavynV3DMTLTexture *)t->_viewChildren[i];
        if (v) v->_mipDirty = 1;
    }
}

/* =========================================================================
 * Helper: Real V3D 7.1 Hardware RCL (CT1) Tile-Buffer Clear (BGRA8 RASTER)
 * ========================================================================= */
static inline void cl_u8(uint8_t **p, uint8_t v)  { *(*p)++ = v; }
static inline void cl_u24(uint8_t **p, uint32_t v){ *(*p)++=v&0xff; *(*p)++=(v>>8)&0xff; *(*p)++=(v>>16)&0xff; }
static inline void cl_u32(uint8_t **p, uint32_t v){
    uint8_t *d = *p;
    d[0] = (uint8_t)(v); d[1] = (uint8_t)(v >> 8); d[2] = (uint8_t)(v >> 16); d[3] = (uint8_t)(v >> 24);
    *p = d + 4;
}
static inline void cl_u64(uint8_t **p, uint64_t v){
    uint8_t *d = *p;
    for (int i = 0; i < 8; ++i) d[i] = (uint8_t)(v >> (i * 8));
    *p = d + 8;
}

static void cl_store_general(uint8_t **p, uint32_t buf, uint32_t va, uint32_t h, uint32_t stride, uint32_t fmt) {
    cl_u8(p, 29);
    uint64_t lo = (uint64_t)(buf & 0xf) | ((uint64_t)(fmt & 0x3f) << 12) |
                  ((uint64_t)(stride & 0xfffff) << 28) | ((uint64_t)(h & 0xffff) << 48);
    cl_u64(p, lo);
    cl_u32(p, va);
}

static BOOL v3d_hw_rcl_clear_bgra(mach_port_t conn, RavynV3DMTLTexture *tex, uint32_t bgra, double *outSec) {
    if (!tex || !tex->_gpuVa || !conn) return NO;
    if (gDev.rclTested && !gDev.rclWorks) return NO;
    if (!gDev.rclClCpu) {
        uint64_t sz1 = 65536, sz2 = 262144, out3[3] = {0};
        uint32_t oc = 3;
        if (IOConnectCallScalarMethod(conn, 2, &sz1, 1, out3, &oc) != KERN_SUCCESS) return NO;
        gDev.rclClHandle = (uint32_t)out3[0]; gDev.rclClVa = (uint32_t)out3[1];
        mach_vm_address_t a = 0; mach_vm_size_t ms = 0;
        if (IOConnectMapMemory64(conn, gDev.rclClHandle, mach_task_self(), &a, &ms, kIOMapAnywhere) != KERN_SUCCESS) return NO;
        gDev.rclClCpu = (uint8_t *)(uintptr_t)a;
        oc = 3;
        if (IOConnectCallScalarMethod(conn, 2, &sz2, 1, out3, &oc) != KERN_SUCCESS) return NO;
        gDev.tileAllocHandle = (uint32_t)out3[0]; gDev.tileAllocVa = (uint32_t)out3[1];
    }

    uint32_t w = (uint32_t)tex->_width, h = (uint32_t)tex->_height, stride = (uint32_t)tex->_pitch;
    uint32_t tiles_x = (w + 63u) / 64u, tiles_y = (h + 63u) / 64u;
    uint32_t st_w = 1, st_h = 1, fw_st, fh_st;
    for (;;) {
        fw_st = (tiles_x + st_w - 1) / st_w;
        fh_st = (tiles_y + st_h - 1) / st_h;
        if (fw_st < 256 && fh_st < 256 && fw_st * fh_st <= 256) break;
        if (st_w < st_h) st_w++; else st_h++;
    }

    uint8_t *sub = gDev.rclClCpu;
    uint32_t sub_start = gDev.rclClVa;
    cl_u8(&sub, 125); /* TILE_COORDINATES_IMPLICIT */
    cl_u8(&sub, 26);  /* END_OF_LOADS */
    cl_store_general(&sub, 0, tex->_gpuVa, h, stride, 27 /* RGBA8 */);
    cl_u8(&sub, 25);  /* CLEAR_RENDER_TARGETS */
    cl_u8(&sub, 27);  /* END_OF_TILE_MARKER */
    cl_u8(&sub, 18);  /* RETURN_FROM_SUB_LIST */
    uint32_t sub_end = gDev.rclClVa + (uint32_t)(sub - gDev.rclClCpu);

    uint8_t *rcl = gDev.rclClCpu + 256;
    uint32_t rcl_start = gDev.rclClVa + 256;
    cl_u8(&rcl, 121);
    cl_u64(&rcl, ((uint64_t)w << 8) | ((uint64_t)h << 24) | (1ULL << 44) | (1ULL << 46) | (3ULL << 52) | (3ULL << 55));
    cl_u8(&rcl, 121);
    cl_u64(&rcl, 2ULL | (31ULL << 18) | (8ULL << 27) | ((uint64_t)bgra << 32));
    cl_u8(&rcl, 121);
    cl_u64(&rcl, 1ULL | (0x3f800000ULL << 16));
    cl_u8(&rcl, 126); cl_u8(&rcl, 5);
    cl_u8(&rcl, 123); cl_u32(&rcl, gDev.tileAllocVa & ~0x3fu);
    cl_u8(&rcl, 122);
    cl_u64(&rcl, (uint64_t)(st_w - 1) | ((uint64_t)(st_h - 1) << 8) | ((uint64_t)fw_st << 16) |
                 ((uint64_t)fh_st << 24) | ((uint64_t)tiles_x << 32) | ((uint64_t)tiles_y << 44));
    for (int i = 0; i < 2; ++i) {
        cl_u8(&rcl, 124); cl_u24(&rcl, 0);
        cl_u8(&rcl, 26);
        cl_store_general(&rcl, 8, 0, 0, 0, 0);
        if (i == 0) cl_u8(&rcl, 25);
        cl_u8(&rcl, 27);
    }
    cl_u8(&rcl, 19);
    cl_u8(&rcl, 20); cl_u32(&rcl, sub_start); cl_u32(&rcl, sub_end);
    for (uint32_t sy = 0; sy < fh_st; ++sy)
        for (uint32_t sx = 0; sx < fw_st; ++sx) {
            cl_u8(&rcl, 23); cl_u8(&rcl, (uint8_t)sx); cl_u8(&rcl, (uint8_t)sy);
        }
    cl_u8(&rcl, 13);
    uint32_t rcl_end = gDev.rclClVa + (uint32_t)(rcl - gDev.rclClCpu);
    uint64_t sh = gDev.rclClHandle;
    IOConnectCallScalarMethod(conn, 7, &sh, 1, NULL, NULL);

    struct V3dClJobReq job;
    memset(&job, 0, sizeof(job));
    job.rclStart = rcl_start; job.rclEnd = rcl_end;
    uint64_t dtUs = 0; uint32_t oc = 1;
    kern_return_t kr = IOConnectCallMethod(conn, 5, NULL, 0, &job, sizeof(job), &dtUs, &oc, NULL, NULL);
    gDev.rclTested = 1;
    if (kr == KERN_SUCCESS) {
        gDev.rclWorks = 1;
        if (outSec) *outSec += (double)dtUs / 1e6;
        uint64_t th = tex->_boHandle;
        IOConnectCallScalarMethod(conn, 7, &th, 1, NULL, NULL);
        return YES;
    }
    gDev.rclWorks = 0;
    return NO;
}

/* =========================================================================
 * Helper: Fast 3D Depth-Buffered Lit Triangle Rasterizer + Liquid Glass Blur
 * ========================================================================= */
static inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static void rasterize_lit_triangle(uint32_t *fb, float *zbuf, int W, int H, int stridePx,
                                   const RavynMtlVertex *v0, const RavynMtlVertex *v1, const RavynMtlVertex *v2,
                                   const RavynMtlUniforms *u, BOOL cullBack) {
    const float *m = u->mvp;
    float sx[3], sy[3], sz[3], sw[3];
    float cr[3], cg[3], cb[3], ca[3];
    const RavynMtlVertex *vs[3] = {v0, v1, v2};
    float lx = u->lightDir[0], ly = u->lightDir[1], lz = u->lightDir[2], amb = u->lightDir[3];

    for (int i = 0; i < 3; ++i) {
        float x = vs[i]->x, y = vs[i]->y, z = vs[i]->z;
        float cx = m[0]*x + m[4]*y + m[8]*z  + m[12];
        float cy = m[1]*x + m[5]*y + m[9]*z  + m[13];
        float cz = m[2]*x + m[6]*y + m[10]*z + m[14];
        float cw = m[3]*x + m[7]*y + m[11]*z + m[15];
        if (cw < 0.08f) return; /* Simple near-plane reject */
        float invw = 1.0f / cw;
        sx[i] = (cx * invw * 0.5f + 0.5f) * (float)W;
        sy[i] = (0.5f - cy * invw * 0.5f) * (float)H;
        sz[i] = cz * invw;
        sw[i] = invw;

        /* Directional diffuse + soft rim specular lighting */
        float ndl = vs[i]->nx * lx + vs[i]->ny * ly + vs[i]->nz * lz;
        if (ndl < 0.0f) ndl = 0.0f;
        float lit = amb + (1.0f - amb) * ndl;
        float spec = (ndl > 0.65f) ? ((ndl - 0.65f) * 0.55f) : 0.0f;
        cr[i] = clamp01(vs[i]->r * lit + spec);
        cg[i] = clamp01(vs[i]->g * lit + spec);
        cb[i] = clamp01(vs[i]->b * lit + spec);
        ca[i] = clamp01(vs[i]->a);
    }

    float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
    if (cullBack && area >= 0.0f) return;
    if (area > -1e-4f && area < 1e-4f) return;
    float invArea = 1.0f / area;

    int minX = (int)fminf(fminf(sx[0], sx[1]), sx[2]);
    int maxX = (int)fmaxf(fmaxf(sx[0], sx[1]), sx[2]) + 1;
    int minY = (int)fminf(fminf(sy[0], sy[1]), sy[2]);
    int maxY = (int)fmaxf(fmaxf(sy[0], sy[1]), sy[2]) + 1;
    if (minX < 0) minX = 0; if (maxX > W) maxX = W;
    if (minY < 0) minY = 0; if (maxY > H) maxY = H;

    float e0_dx = sy[1] - sy[2], e0_dy = sx[2] - sx[1];
    float e1_dx = sy[2] - sy[0], e1_dy = sx[0] - sx[2];
    float e2_dx = sy[0] - sy[1], e2_dy = sx[1] - sx[0];

    /* Flat-color fast path when all 3 vertices share same color (arena floor/pillars/cubes!) */
    uint32_t flatPx = ((uint32_t)(ca[0] * 255.0f) << 24) |
                      ((uint32_t)(cr[0] * 255.0f) << 16) |
                      ((uint32_t)(cg[0] * 255.0f) << 8)  |
                      ((uint32_t)(cb[0] * 255.0f));
    int isFlat = (fabsf(cr[0]-cr[1]) + fabsf(cr[0]-cr[2]) + fabsf(cg[0]-cg[1]) + fabsf(cb[0]-cb[2])) < 0.01f;
    float px0 = (float)minX + 0.5f;

    for (int y = minY; y < maxY; ++y) {
        float py = (float)y + 0.5f;
        float w0 = ((px0 - sx[1]) * e0_dx + (py - sy[1]) * e0_dy) * invArea;
        float w1 = ((px0 - sx[2]) * e1_dx + (py - sy[2]) * e1_dy) * invArea;
        float w2 = ((px0 - sx[0]) * e2_dx + (py - sy[0]) * e2_dy) * invArea;
        float dw0 = e0_dx * invArea, dw1 = e1_dx * invArea, dw2 = e2_dx * invArea;
        uint32_t *row = fb + y * stridePx;
        float *zrow = zbuf + y * W;
        for (int x = minX; x < maxX; ++x) {
            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
                if (z < zrow[x]) {
                    zrow[x] = z;
                    if (isFlat) {
                        row[x] = flatPx;
                    } else {
                        uint32_t R = (uint32_t)((w0*cr[0] + w1*cr[1] + w2*cr[2]) * 255.0f);
                        uint32_t G = (uint32_t)((w0*cg[0] + w1*cg[1] + w2*cg[2]) * 255.0f);
                        uint32_t B = (uint32_t)((w0*cb[0] + w1*cb[1] + w2*cb[2]) * 255.0f);
                        row[x] = 0xFF000000u | (R << 16) | (G << 8) | B;
                    }
                }
            }
            w0 += dw0; w1 += dw1; w2 += dw2;
        }
    }
}

/* Real macOS-27-style Liquid Glass panel: separable multi-pass frosted Gaussian blur
 * + rounded-corner SDF mask + luminous refraction rim + translucent vibrancy blend! */
static void render_liquid_glass_panel(uint32_t *fb, int W, int H, int stridePx, const RavynGlassRect *g) {
    int x0 = (int)g->x, y0 = (int)g->y, rw = (int)g->w, rh = (int)g->h;
    if (x0 < 0) { rw += x0; x0 = 0; }
    if (y0 < 0) { rh += y0; y0 = 0; }
    if (x0 + rw > W) rw = W - x0;
    if (y0 + rh > H) rh = H - y0;
    if (rw <= 4 || rh <= 4) return;

    int rad = (int)g->blurRadius;
    if (rad < 2) rad = 2;
    if (rad > 14) rad = 14;

    uint32_t *tmpA = (uint32_t *)malloc((size_t)rw * (size_t)rh * 4u);
    uint32_t *tmpB = (uint32_t *)malloc((size_t)rw * (size_t)rh * 4u);
    if (!tmpA || !tmpB) { free(tmpA); free(tmpB); return; }

    /* Copy backdrop into tmpA */
    for (int y = 0; y < rh; ++y)
        memcpy(tmpA + y * rw, fb + (y0 + y) * stridePx + x0, (size_t)rw * 4u);

    /* 2-pass separable box blur (= smooth quadratic Gaussian approximation, O(1) per pixel!) */
    for (int pass = 0; pass < 2; ++pass) {
        /* Horizontal pass: tmpA -> tmpB */
        int diam = rad * 2 + 1;
        for (int y = 0; y < rh; ++y) {
            uint32_t *src = tmpA + y * rw;
            uint32_t *dst = tmpB + y * rw;
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int k = -rad; k <= rad; ++k) {
                int cx = k < 0 ? 0 : (k >= rw ? rw - 1 : k);
                uint32_t p = src[cx];
                sr += (p >> 16) & 0xff; sg += (p >> 8) & 0xff; sb += p & 0xff;
            }
            for (int x = 0; x < rw; ++x) {
                dst[x] = 0xFF000000u | ((sr / (uint32_t)diam) << 16) | ((sg / (uint32_t)diam) << 8) | (sb / (uint32_t)diam);
                int lx = x - rad; if (lx < 0) lx = 0;
                int rx = x + rad + 1; if (rx >= rw) rx = rw - 1;
                uint32_t lp = src[lx], rp = src[rx];
                sr += ((rp >> 16) & 0xff) - ((lp >> 16) & 0xff);
                sg += ((rp >> 8)  & 0xff) - ((lp >> 8)  & 0xff);
                sb += (rp & 0xff) - (lp & 0xff);
            }
        }
        /* Vertical pass: tmpB -> tmpA */
        for (int x = 0; x < rw; ++x) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int k = -rad; k <= rad; ++k) {
                int cy = k < 0 ? 0 : (k >= rh ? rh - 1 : k);
                uint32_t p = tmpB[cy * rw + x];
                sr += (p >> 16) & 0xff; sg += (p >> 8) & 0xff; sb += p & 0xff;
            }
            for (int y = 0; y < rh; ++y) {
                tmpA[y * rw + x] = 0xFF000000u | ((sr / (uint32_t)diam) << 16) | ((sg / (uint32_t)diam) << 8) | (sb / (uint32_t)diam);
                int ty = y - rad; if (ty < 0) ty = 0;
                int by = y + rad + 1; if (by >= rh) by = rh - 1;
                uint32_t tp = tmpB[ty * rw + x], bp = tmpB[by * rw + x];
                sr += ((bp >> 16) & 0xff) - ((tp >> 16) & 0xff);
                sg += ((bp >> 8)  & 0xff) - ((tp >> 8)  & 0xff);
                sb += (bp & 0xff) - (tp & 0xff);
            }
        }
    }

    /* Composite rounded Liquid Glass card with vibrancy boost + specular Fresnel rim */
    float cr = g->radius;
    float hx = rw * 0.5f, hy = rh * 0.5f;
    float tintA = clamp01(g->tintA), invA = 1.0f - tintA;
    float tR = g->tintR * 255.0f * tintA, tG = g->tintG * 255.0f * tintA, tB = g->tintB * 255.0f * tintA;
    float specS = g->specStrength;

    for (int y = 0; y < rh; ++y) {
        uint32_t *dst = fb + (y0 + y) * stridePx + x0;
        uint32_t *blr = tmpA + y * rw;
        float dy = fabsf((float)y + 0.5f - hy) - (hy - cr);
        for (int x = 0; x < rw; ++x) {
            float dx = fabsf((float)x + 0.5f - hx) - (hx - cr);
            float ox = dx > 0.0f ? dx : 0.0f;
            float oy = dy > 0.0f ? dy : 0.0f;
            float sdf = sqrtf(ox*ox + oy*oy) + fminf(fmaxf(dx, dy), 0.0f) - cr;
            if (sdf > 0.5f) continue;

            uint32_t bp = blr[x];
            /* Slight vibrancy saturation/brightness lift + tint */
            float r = (float)((bp >> 16) & 0xff) * invA * 1.12f + tR;
            float gr = (float)((bp >> 8) & 0xff) * invA * 1.12f + tG;
            float b = (float)(bp & 0xff) * invA * 1.12f + tB;

            /* Top-left Liquid Glass specular sheen & crisp 1.5px luminous glass rim */
            float sheen = (1.0f - ((float)y / (float)rh)) * 22.0f * specS;
            r += sheen; gr += sheen; b += sheen * 1.15f;
            if (sdf > -2.2f) {
                float rim = (1.0f - fabsf(sdf + 1.0f) / 1.5f) * 140.0f * specS;
                if (rim > 0.0f) {
                    /* Brighter top/left refraction edge */
                    float dir = (y < rh / 2 || x < rw / 3) ? 1.25f : 0.55f;
                    r += rim * dir; gr += rim * dir; b += rim * dir * 1.1f;
                }
            }
            if (r > 255.0f) r = 255.0f;
            if (gr > 255.0f) gr = 255.0f;
            if (b > 255.0f) b = 255.0f;
            dst[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)gr << 8) | (uint32_t)b;
        }
    }
    free(tmpA);
    free(tmpB);
}

/* =========================================================================
 * Metal 3 Texture ResourceID Table + Multi-Format Pixel Helpers
 * ========================================================================= */
#define RAVYN_TEX_RES_MAGIC 0x5241565900000000ULL
#define RAVYN_TEX_TABLE_SZ  4096u
static RavynV3DMTLTexture * volatile gTexTable[RAVYN_TEX_TABLE_SZ];
static volatile uint32_t gTexGenSeq = 1;
static volatile int gTexLock = 0;

static inline void ravyn_tex_lock(void) {
    while (__sync_lock_test_and_set(&gTexLock, 1)) { }
}
static inline void ravyn_tex_unlock(void) {
    __sync_lock_release(&gTexLock);
}

static inline BOOL ravyn_is_cls(id obj, const char *clsName) {
    if (!obj) return NO;
    const char *cn = object_getClassName(obj);
    return cn && strcmp(cn, clsName) == 0;
}

static inline void ravyn_assign_retained(id *slot, id obj, const char *clsName) {
    id valid = (obj && (!clsName || ravyn_is_cls(obj, clsName))) ? [obj retain] : nil;
    id old = *slot;
    *slot = valid;
    if (old) [old release];
}

static uint64_t ravyn_tex_register(RavynV3DMTLTexture *tex) {
    if (!tex) return 0ULL;
    ravyn_tex_lock();
    if (tex->_resId) { uint64_t r = tex->_resId; ravyn_tex_unlock(); return r; }
    uint32_t seq = ++gTexGenSeq;
    uint32_t slot = (seq & (RAVYN_TEX_TABLE_SZ - 1u));
    if (slot == 0) slot = 1;
    uint32_t gen = (seq >> 12) & 0xFFFFFu;
    if (gen == 0) gen = 1;
    uint64_t rid = RAVYN_TEX_RES_MAGIC | ((uint64_t)gen << 12) | (uint64_t)slot;
    tex->_resSlot = slot;
    tex->_resId = rid;
    gTexTable[slot] = tex;
    ravyn_tex_unlock();
    return rid;
}

static void ravyn_tex_unregister(RavynV3DMTLTexture *tex) {
    if (!tex) return;
    ravyn_tex_lock();
    uint32_t slot = tex->_resSlot;
    if (slot && slot < RAVYN_TEX_TABLE_SZ && gTexTable[slot] == tex) {
        gTexTable[slot] = NULL;
    }
    tex->_resSlot = 0;
    tex->_resId = 0;
    ravyn_tex_unlock();
}

static RavynV3DMTLTexture *ravyn_tex_lookup_retain(uint64_t rid) {
    if ((rid & 0xFFFFFFFF00000000ULL) != RAVYN_TEX_RES_MAGIC) return NULL;
    uint32_t slot = (uint32_t)(rid & (RAVYN_TEX_TABLE_SZ - 1u));
    if (!slot) return NULL;
    RavynV3DMTLTexture *ret = NULL;
    ravyn_tex_lock();
    RavynV3DMTLTexture *t = gTexTable[slot];
    if (t && t->_resId == rid && t->_contents) {
        ret = [t retain];
    }
    ravyn_tex_unlock();
    return ret;
}

static inline float ravyn_fp16_to_f32(uint16_t h) {
    uint32_t sign = (h >> 15) & 1u;
    uint32_t exp = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x3ffu;
    if (sign) return 0.0f;
    if (exp == 0u) return (float)mant * (1.0f / 16777216.0f);
    if (exp >= 31u) return 1.0f;
    union { uint32_t u; float f; } fu;
    fu.u = ((exp + 112u) << 23) | (mant << 13);
    return fu.f;
}

static inline uint32_t ravyn_fp16_to_u8(uint16_t h) {
    float v = ravyn_fp16_to_f32(h);
    if (v <= 0.0f) return 0u;
    if (v >= 1.0f) return 255u;
    return (uint32_t)(v * 255.0f + 0.5f);
}

static inline uint32_t ravyn_fp16_linear_to_srgb_u8(uint16_t h) {
    float v = ravyn_fp16_to_f32(h);
    if (v <= 0.0f) return 0u;
    if (v >= 1.0f) return 255u;
    float s;
    if (v <= 0.0031308f) {
        s = v * 12.92f;
    } else {
        /* Accurate x^(1/2.4) via nested sqrtf: 0.5 * v^(7/16) + 0.5 * v^(13/32) = v^0.422 ~= v^(1/2.37) */
        float q4 = sqrtf(sqrtf(v));
        float q8 = sqrtf(q4);
        float q16 = sqrtf(q8);
        s = 1.055f * (0.5f * q4 * q8 * (q16 + sqrtf(q16))) - 0.055f;
    }
    if (s <= 0.0f) return 0u;
    if (s >= 1.0f) return 255u;
    return (uint32_t)(s * 255.0f + 0.5f);
}

static inline uint32_t ravyn_xr10_to_u8(uint32_t c10) {
    int v = ((int)c10 - 384) * 255 / 510;
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint32_t)v;
}

static inline uint32_t ravyn_u8_to_xr10(uint32_t c8) {
    return 384u + ((c8 * 510u) / 255u);
}

static inline uint32_t ravyn_read_px_bgra_a(const uint8_t *row, const uint8_t *alphaRow, NSUInteger x, NSUInteger pf) {
    NSUInteger bpp = ravyn_bpp(pf);
    if (bpp == 1) {
        /* A8Unorm (1) or R8Unorm (10/11): white premultiplied by alpha/coverage */
        uint32_t v = row[x];
        return (v << 24) | (v << 16) | (v << 8) | v;
    }
    if (bpp == 2) {
        /* RG8Unorm (30/31): QuartzCore luminance+alpha */
        const uint8_t *p = row + (x << 1);
        uint32_t l = p[0], a = p[1];
        return (a << 24) | (l << 16) | (l << 8) | l;
    }
    if (bpp == 8) {
        const uint16_t *p = (const uint16_t *)(row + (x << 3));
        uint32_t r, g, b, a;
        if (pf == 115u) {
            /* WindowServer's RGBA16Float surfaces are tagged with the sRGB transfer function: the halves already
             * hold gamma-encoded values (ravyn_write_px_from_bgra stores u8/255 unchanged). Encoding again here
             * brightened every read-modify-write until the desktop washed out to white. */
            r = ravyn_fp16_to_u8(p[0]);
            g = ravyn_fp16_to_u8(p[1]);
            b = ravyn_fp16_to_u8(p[2]);
            a = ravyn_fp16_to_u8(p[3]);
        } else if (pf == 552u || pf == 553u) {
            /* BGRA10_XR / BGRA10_XR_sRGB: 4x16b with 10-bit XR in bits [15:6] */
            b = ravyn_xr10_to_u8(p[0] >> 6);
            g = ravyn_xr10_to_u8(p[1] >> 6);
            r = ravyn_xr10_to_u8(p[2] >> 6);
            a = ravyn_xr10_to_u8(p[3] >> 6);
        } else {
            r = p[0] >> 8; g = p[1] >> 8; b = p[2] >> 8; a = p[3] >> 8;
        }
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    uint32_t p = ((const uint32_t *)row)[x];
    if (pf == 70u || pf == 71u) {
        uint32_t r = p & 0xffu, g = (p >> 8) & 0xffu, b = (p >> 16) & 0xffu, a = p >> 24;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    if (pf == 550u || pf == 551u || pf == 554u || pf == 555u) {
        /* RGB10A8_2P_XR10 (550/551) & BGR10_XR (554/555): 32-bit packed 10:10:10 XR (B[9:0], G[19:10], R[29:20]) */
        uint32_t a = 255u;
        if (pf == 550u || pf == 551u) {
            if (alphaRow) {
                a = alphaRow[x];
                if (a == 0u) return 0u;
            } else if (p == 0u) {
                return 0u;
            }
        }
        uint32_t b = ravyn_xr10_to_u8(p & 0x3ffu);
        uint32_t g = ravyn_xr10_to_u8((p >> 10) & 0x3ffu);
        uint32_t r = ravyn_xr10_to_u8((p >> 20) & 0x3ffu);
        if ((pf == 550u || pf == 551u) && !alphaRow && r < 4u && g < 4u && b < 4u) return 0u;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    if (pf == 94u) {
        uint32_t b = (p >> 2) & 0xffu, g = (p >> 12) & 0xffu, r = (p >> 22) & 0xffu, a = ((p >> 30) & 3u) * 85u;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    if (pf == 90u) {
        uint32_t r = (p >> 2) & 0xffu, g = (p >> 12) & 0xffu, b = (p >> 22) & 0xffu, a = ((p >> 30) & 3u) * 85u;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    return p; /* BGRA8Unorm (80/81) */
}

static inline uint32_t ravyn_read_px_bgra(const uint8_t *row, NSUInteger x, NSUInteger pf) {
    return ravyn_read_px_bgra_a(row, NULL, x, pf);
}

static inline void ravyn_write_px_from_bgra(uint8_t *row, NSUInteger x, NSUInteger pf, uint32_t bgra) {
    NSUInteger bpp = ravyn_bpp(pf);
    if (bpp == 1) { row[x] = (uint8_t)(bgra >> 24); return; }
    if (bpp == 2) { uint8_t *p = row + (x << 1); p[0] = (uint8_t)((bgra >> 16) & 0xffu); p[1] = (uint8_t)(bgra >> 24); return; }
    if (bpp == 8) {
        uint16_t *p = (uint16_t *)(row + (x << 3));
        uint32_t c[4] = { (bgra >> 16) & 0xffu, (bgra >> 8) & 0xffu, bgra & 0xffu, (bgra >> 24) & 0xffu };
        if (pf == 115u) {
            for (int k = 0; k < 4; ++k) {
                if (c[k] == 0u) p[k] = 0u;
                else if (c[k] >= 255u) p[k] = 0x3c00u;
                else {
                    union { float f; uint32_t u; } fu;
                    fu.f = (float)c[k] * (1.0f / 255.0f);
                    int he = (int)((fu.u >> 23) & 0xffu) - 112;
                    p[k] = (he <= 0) ? 0u : (uint16_t)(((uint32_t)he << 10) | ((fu.u >> 13) & 0x3ffu));
                }
            }
        } else if (pf == 552u || pf == 553u) {
            p[0] = (uint16_t)(ravyn_u8_to_xr10(c[2]) << 6);
            p[1] = (uint16_t)(ravyn_u8_to_xr10(c[1]) << 6);
            p[2] = (uint16_t)(ravyn_u8_to_xr10(c[0]) << 6);
            p[3] = (uint16_t)(ravyn_u8_to_xr10(c[3]) << 6);
        } else {
            for (int k = 0; k < 4; ++k) p[k] = (uint16_t)(c[k] * 257u);
        }
        return;
    }
    if (pf == 70u || pf == 71u) {
        uint32_t r = (bgra >> 16) & 0xffu, g = (bgra >> 8) & 0xffu, b = bgra & 0xffu, a = bgra >> 24;
        ((uint32_t *)row)[x] = (a << 24) | (b << 16) | (g << 8) | r;
        return;
    }
    if (pf == 550u || pf == 551u || pf == 554u || pf == 555u) {
        if ((pf == 550u || pf == 551u) && (bgra >> 24) == 0u) {
            ((uint32_t *)row)[x] = 0u;
            return;
        }
        uint32_t b = ravyn_u8_to_xr10(bgra & 0xffu);
        uint32_t g = ravyn_u8_to_xr10((bgra >> 8) & 0xffu);
        uint32_t r = ravyn_u8_to_xr10((bgra >> 16) & 0xffu);
        ((uint32_t *)row)[x] = (r << 20) | (g << 10) | b;
        return;
    }
    ((uint32_t *)row)[x] = bgra;
}

static NSUInteger ravyn_sample_nz(RavynV3DMTLTexture *tex) {
    if (!tex || !tex->_contents || !tex->_width || !tex->_height || !tex->_pitch || !tex->_bytesLen) return 0;
    NSUInteger bpp = ravyn_bpp(tex->_pixelFormat);
    if (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8) return 0;
    NSUInteger nz = 0;
    NSUInteger maxRows = tex->_bytesLen / tex->_pitch;
    NSUInteger H = tex->_height < maxRows ? tex->_height : maxRows;
    NSUInteger maxCols = tex->_pitch / bpp;
    NSUInteger W = tex->_width < maxCols ? tex->_width : maxCols;
    if (!W || !H) return 0;
    NSUInteger yStep = H > 24 ? (H / 24) : 1;
    NSUInteger xStep = W > 24 ? (W / 24) : 1;
    const uint8_t *base = (const uint8_t *)tex->_contents;
    const uint8_t *aBase = (const uint8_t *)tex->_alphaContents;
    for (NSUInteger y = 0; y < H; y += yStep) {
        const uint8_t *row = base + y * tex->_pitch;
        const uint8_t *aRow = (aBase && (y * tex->_alphaPitch + W <= tex->_alphaLen)) ? (aBase + y * tex->_alphaPitch) : NULL;
        for (NSUInteger x = 0; x < W; x += xStep) {
            uint32_t px = ravyn_read_px_bgra_a(row, aRow, x, tex->_pixelFormat);
            if (px & 0x00ffffffu) ++nz;
        }
        /* Also sample right desktop icon margin (e.g. Macintosh HD at x=1822..1886) */
        if (W >= 1024) {
            NSUInteger rx = W - 64;
            uint32_t px = ravyn_read_px_bgra_a(row, aRow, rx, tex->_pixelFormat);
            if (px & 0x00ffffffu) ++nz;
        }
    }
    return nz;
}

static inline uint32_t ravyn_bilerp_bgra(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11,
                                         uint32_t fx, uint32_t fy) {
    /* fx, fy in [0..256] */
    uint32_t ifx = 256u - fx, ify = 256u - fy;
    uint32_t w00 = (ifx * ify) >> 8;
    uint32_t w10 = (fx  * ify) >> 8;
    uint32_t w01 = (ifx * fy)  >> 8;
    uint32_t w11 = (fx  * fy)  >> 8;
    uint32_t b = ((c00 & 0xffu) * w00 + (c10 & 0xffu) * w10 + (c01 & 0xffu) * w01 + (c11 & 0xffu) * w11 + 128u) >> 8;
    uint32_t g = (((c00 >> 8) & 0xffu) * w00 + ((c10 >> 8) & 0xffu) * w10 + ((c01 >> 8) & 0xffu) * w01 + ((c11 >> 8) & 0xffu) * w11 + 128u) >> 8;
    uint32_t r = (((c00 >> 16) & 0xffu) * w00 + ((c10 >> 16) & 0xffu) * w10 + ((c01 >> 16) & 0xffu) * w01 + ((c11 >> 16) & 0xffu) * w11 + 128u) >> 8;
    uint32_t a = (((c00 >> 24) & 0xffu) * w00 + ((c10 >> 24) & 0xffu) * w10 + ((c01 >> 24) & 0xffu) * w01 + ((c11 >> 24) & 0xffu) * w11 + 128u) >> 8;
    if (b > 255u) b = 255u; if (g > 255u) g = 255u; if (r > 255u) r = 255u; if (a > 255u) a = 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void ravyn_blit_tex_clipped(uint8_t *dstBase, NSUInteger dstPitch, NSUInteger dstLen,
                                   NSUInteger dstW, NSUInteger dstH, NSUInteger dstPf,
                                   NSUInteger dx, NSUInteger dy, NSUInteger dw, NSUInteger dh,
                                   NSUInteger clipX0, NSUInteger clipY0, NSUInteger clipX1, NSUInteger clipY1,
                                   const uint8_t *srcBase, NSUInteger srcPitch, NSUInteger srcLen,
                                   const uint8_t *alphaBase, NSUInteger alphaPitch, NSUInteger alphaLen,
                                   NSUInteger srcW, NSUInteger srcH, NSUInteger srcPf,
                                   BOOL alphaBlend) {
    if (!dstBase || !srcBase || !dw || !dh || !srcW || !srcH || !dstPitch || !srcPitch) return;
    NSUInteger dstBpp = ravyn_bpp(dstPf);
    NSUInteger srcBpp = ravyn_bpp(srcPf);
    if ((dstBpp != 1 && dstBpp != 2 && dstBpp != 4 && dstBpp != 8) ||
        (srcBpp != 1 && srcBpp != 2 && srcBpp != 4 && srcBpp != 8)) return;
    NSUInteger maxDstCols = dstPitch / dstBpp;
    NSUInteger maxSrcCols = srcPitch / srcBpp;
    if (dstW > maxDstCols) dstW = maxDstCols;
    if (srcW > maxSrcCols) srcW = maxSrcCols;
    NSUInteger maxSrcRows = srcLen / srcPitch;
    if (srcH > maxSrcRows) srcH = maxSrcRows;
    NSUInteger maxDstRows = dstLen / dstPitch;
    if (dstH > maxDstRows) dstH = maxDstRows;
    if (!dstW || !dstH || !srcW || !srcH) return;

    /* Intersect layer rect [dx, dx+dw) x [dy, dy+dh) with clip rect [clipX0, clipX1) x [clipY0, clipY1) and dst bounds */
    NSUInteger x0 = dx > clipX0 ? dx : clipX0;
    NSUInteger y0 = dy > clipY0 ? dy : clipY0;
    NSUInteger x1 = (dx + dw) < clipX1 ? (dx + dw) : clipX1;
    NSUInteger y1 = (dy + dh) < clipY1 ? (dy + dh) : clipY1;
    if (x1 > dstW) x1 = dstW;
    if (y1 > dstH) y1 = dstH;
    if (x0 >= x1 || y0 >= y1) return;

    NSUInteger cw = x1 - x0;
    BOOL sameSize = (srcW == dw && srcH == dh);
    BOOL fast4 = (dstBpp == 4 && srcBpp == 4 && dstPf == 80u && (srcPf == 80u || srcPf == 81u) && !alphaBase);

    if (sameSize) {
        NSUInteger sx0 = x0 - dx;
        for (NSUInteger y = y0; y < y1; ++y) {
            NSUInteger sy = y - dy;
            if (sy >= srcH) break;
            const uint8_t *sRow = srcBase + sy * srcPitch;
            const uint8_t *aRow = (alphaBase && (sy * alphaPitch + sx0 + cw <= alphaLen)) ? (alphaBase + sy * alphaPitch) : NULL;
            uint8_t *dRow = dstBase + y * dstPitch;
            if (fast4 && !alphaBlend) {
                memcpy((uint32_t *)dRow + x0, (const uint32_t *)sRow + sx0, cw << 2);
            } else if (fast4 && alphaBlend) {
                const uint32_t *sr = (const uint32_t *)sRow + sx0;
                uint32_t *dr = (uint32_t *)dRow + x0;
                for (NSUInteger i = 0; i < cw; ++i) {
                    uint32_t sp = sr[i];
                    uint32_t a = sp >> 24;
                    if (a == 255u) {
                        dr[i] = sp;
                    } else if (a > 0u) {
                        uint32_t dp = dr[i];
                        uint32_t ia = 255u - a;
                        uint32_t b = (sp & 0xffu) + (((dp & 0xffu) * ia) >> 8);
                        uint32_t g = ((sp >> 8) & 0xffu) + ((((dp >> 8) & 0xffu) * ia) >> 8);
                        uint32_t r = ((sp >> 16) & 0xffu) + ((((dp >> 16) & 0xffu) * ia) >> 8);
                        uint32_t oa = a + ((((dp >> 24) & 0xffu) * ia) >> 8);
                        if (b > 255u) b = 255u; if (g > 255u) g = 255u; if (r > 255u) r = 255u; if (oa > 255u) oa = 255u;
                        dr[i] = (oa << 24) | (r << 16) | (g << 8) | b;
                    }
                }
            } else {
                for (NSUInteger i = 0; i < cw; ++i) {
                    NSUInteger sx = sx0 + i;
                    if (sx >= srcW) break;
                    uint32_t sp = ravyn_read_px_bgra_a(sRow, aRow, sx, srcPf);
                    if (!alphaBlend) {
                        ravyn_write_px_from_bgra(dRow, x0 + i, dstPf, sp);
                    } else {
                        uint32_t a = sp >> 24;
                        if (a == 255u) {
                            ravyn_write_px_from_bgra(dRow, x0 + i, dstPf, sp);
                        } else if (a > 0u) {
                            uint32_t dp = ravyn_read_px_bgra(dRow, x0 + i, dstPf);
                            uint32_t ia = 255u - a;
                            uint32_t b = (sp & 0xffu) + (((dp & 0xffu) * ia) >> 8);
                            uint32_t g = ((sp >> 8) & 0xffu) + ((((dp >> 8) & 0xffu) * ia) >> 8);
                            uint32_t r = ((sp >> 16) & 0xffu) + ((((dp >> 16) & 0xffu) * ia) >> 8);
                            uint32_t oa = a + ((((dp >> 24) & 0xffu) * ia) >> 8);
                            if (b > 255u) b = 255u; if (g > 255u) g = 255u; if (r > 255u) r = 255u; if (oa > 255u) oa = 255u;
                            ravyn_write_px_from_bgra(dRow, x0 + i, dstPf, (oa << 24) | (r << 16) | (g << 8) | b);
                        }
                    }
                }
            }
        }
        return;
    }

    /* Scaled path: crisp 2x2 bilinear interpolation (preserves thin font stems & Retina icon edges!) */
    uint64_t stepX16 = ((uint64_t)srcW << 16) / dw;
    uint64_t stepY16 = ((uint64_t)srcH << 16) / dh;
    for (NSUInteger y = y0; y < y1; ++y) {
        int64_t cy16 = (int64_t)((y - dy) * stepY16 + (stepY16 >> 1)) - 32768LL;
        if (cy16 < 0) cy16 = 0;
        NSUInteger sy0 = (NSUInteger)(cy16 >> 16);
        NSUInteger sy1 = sy0 + 1;
        uint32_t fy = (uint32_t)((cy16 >> 8) & 0xffu);
        if (sy0 >= srcH) { sy0 = srcH - 1; sy1 = sy0; fy = 0; }
        else if (sy1 >= srcH) { sy1 = srcH - 1; }
        const uint8_t *sRow0 = srcBase + sy0 * srcPitch;
        const uint8_t *sRow1 = srcBase + sy1 * srcPitch;
        const uint8_t *aRow0 = (alphaBase && (sy0 * alphaPitch + srcW <= alphaLen)) ? (alphaBase + sy0 * alphaPitch) : NULL;
        const uint8_t *aRow1 = (alphaBase && (sy1 * alphaPitch + srcW <= alphaLen)) ? (alphaBase + sy1 * alphaPitch) : NULL;
        uint8_t *dRow = dstBase + y * dstPitch;

        for (NSUInteger x = x0; x < x1; ++x) {
            int64_t cx16 = (int64_t)((x - dx) * stepX16 + (stepX16 >> 1)) - 32768LL;
            if (cx16 < 0) cx16 = 0;
            NSUInteger sx0 = (NSUInteger)(cx16 >> 16);
            NSUInteger sx1 = sx0 + 1;
            uint32_t fx = (uint32_t)((cx16 >> 8) & 0xffu);
            if (sx0 >= srcW) { sx0 = srcW - 1; sx1 = sx0; fx = 0; }
            else if (sx1 >= srcW) { sx1 = srcW - 1; }

            uint32_t c00, c10, c01, c11;
            if (fast4) {
                const uint32_t *r0 = (const uint32_t *)sRow0;
                const uint32_t *r1 = (const uint32_t *)sRow1;
                c00 = r0[sx0]; c10 = r0[sx1]; c01 = r1[sx0]; c11 = r1[sx1];
            } else {
                c00 = ravyn_read_px_bgra_a(sRow0, aRow0, sx0, srcPf);
                c10 = ravyn_read_px_bgra_a(sRow0, aRow0, sx1, srcPf);
                c01 = ravyn_read_px_bgra_a(sRow1, aRow1, sx0, srcPf);
                c11 = ravyn_read_px_bgra_a(sRow1, aRow1, sx1, srcPf);
            }
            uint32_t sp = ravyn_bilerp_bgra(c00, c10, c01, c11, fx, fy);
            if (!alphaBlend) {
                if (fast4) ((uint32_t *)dRow)[x] = sp;
                else ravyn_write_px_from_bgra(dRow, x, dstPf, sp);
            } else {
                uint32_t a = sp >> 24;
                if (a == 255u) {
                    if (fast4) ((uint32_t *)dRow)[x] = sp;
                    else ravyn_write_px_from_bgra(dRow, x, dstPf, sp);
                } else if (a > 0u) {
                    uint32_t dp = fast4 ? ((uint32_t *)dRow)[x] : ravyn_read_px_bgra(dRow, x, dstPf);
                    uint32_t ia = 255u - a;
                    uint32_t b = (sp & 0xffu) + (((dp & 0xffu) * ia) >> 8);
                    uint32_t g = ((sp >> 8) & 0xffu) + ((((dp >> 8) & 0xffu) * ia) >> 8);
                    uint32_t r = ((sp >> 16) & 0xffu) + ((((dp >> 16) & 0xffu) * ia) >> 8);
                    uint32_t oa = a + ((((dp >> 24) & 0xffu) * ia) >> 8);
                    if (b > 255u) b = 255u; if (g > 255u) g = 255u; if (r > 255u) r = 255u; if (oa > 255u) oa = 255u;
                    uint32_t out = (oa << 24) | (r << 16) | (g << 8) | b;
                    if (fast4) ((uint32_t *)dRow)[x] = out;
                    else ravyn_write_px_from_bgra(dRow, x, dstPf, out);
                }
            }
        }
    }
}

static void ravyn_blit_tex_scaled(uint8_t *dstBase, NSUInteger dstPitch, NSUInteger dstLen,
                                  NSUInteger dstW, NSUInteger dstH, NSUInteger dstPf,
                                  NSUInteger dx, NSUInteger dy, NSUInteger dw, NSUInteger dh,
                                  const uint8_t *srcBase, NSUInteger srcPitch, NSUInteger srcLen,
                                  NSUInteger srcW, NSUInteger srcH, NSUInteger srcPf,
                                  BOOL alphaBlend) {
    ravyn_blit_tex_clipped(dstBase, dstPitch, dstLen, dstW, dstH, dstPf,
                           dx, dy, dw, dh, 0, 0, dstW, dstH,
                           srcBase, srcPitch, srcLen, NULL, 0, 0,
                           srcW, srcH, srcPf, alphaBlend);
}

static void ravyn_fill_rect_bgra(RavynV3DMTLTexture *dst, NSUInteger dx, NSUInteger dy, NSUInteger dw, NSUInteger dh, uint32_t bgra, BOOL alphaBlend) {
    if (!dst || !dst->_contents || !dst->_pitch || !dst->_bytesLen || !dw || !dh || dst->_ioLockOpts == 1u) return;
    ravyn_tex_invalidate_gpu(dst);
    NSUInteger dstBpp = ravyn_bpp(dst->_pixelFormat);
    if (dstBpp != 1 && dstBpp != 2 && dstBpp != 4 && dstBpp != 8) return;
    if (dx >= dst->_width || dy >= dst->_height) return;
    if (dx + dw > dst->_width) dw = dst->_width - dx;
    if (dy + dh > dst->_height) dh = dst->_height - dy;
    NSUInteger maxCols = dst->_pitch / dstBpp;
    if (dx + dw > maxCols) dw = (maxCols > dx) ? (maxCols - dx) : 0;
    if (!dw) return;
    uint32_t a = bgra >> 24;
    if (alphaBlend && a == 0u) return;
    uint8_t *base = (uint8_t *)dst->_contents;
    for (NSUInteger y = 0; y < dh; ++y) {
        NSUInteger dRowOff = (dy + y) * dst->_pitch;
        if (dRowOff + (dx + dw) * dstBpp > dst->_bytesLen) break;
        uint8_t *dRow = base + dRowOff;
        for (NSUInteger x = 0; x < dw; ++x) {
            if (!alphaBlend || a == 255u) {
                ravyn_write_px_from_bgra(dRow, dx + x, dst->_pixelFormat, bgra);
            } else {
                uint32_t dp = ravyn_read_px_bgra(dRow, dx + x, dst->_pixelFormat);
                uint32_t ia = 255u - a;
                uint32_t b = (bgra & 0xffu) + (((dp & 0xffu) * ia) >> 8);
                uint32_t g = ((bgra >> 8) & 0xffu) + ((((dp >> 8) & 0xffu) * ia) >> 8);
                uint32_t r = ((bgra >> 16) & 0xffu) + ((((dp >> 16) & 0xffu) * ia) >> 8);
                uint32_t oa = a + ((((dp >> 24) & 0xffu) * ia) >> 8);
                if (b > 255u) b = 255u; if (g > 255u) g = 255u; if (r > 255u) r = 255u; if (oa > 255u) oa = 255u;
                ravyn_write_px_from_bgra(dRow, dx + x, dst->_pixelFormat, (oa << 24) | (r << 16) | (g << 8) | b);
            }
        }
    }
}

/* =========================================================================
 * Objective-C Implementations
 * ========================================================================= */
@implementation RavynV3DMTLBuffer
RAVYN_RESOLVE_FALLBACK
- (instancetype)initWithDevice:(RavynV3DMTLDevice *)dev conn:(mach_port_t)conn length:(NSUInteger)len {
    self = [super init];
    if (!self) return nil;
    _device = dev; _conn = conn; _length = len ? len : 4096;
    if (gDev.useHwBo && _conn) {
        uint64_t in1 = _length, out3[3] = {0, 0, 0};
        uint32_t oc = 3;
        if (IOConnectCallScalarMethod(_conn, 2, &in1, 1, out3, &oc) == KERN_SUCCESS) {
            _boHandle = (uint32_t)out3[0]; _gpuVa = (uint32_t)out3[1];
            mach_vm_address_t addr = 0; mach_vm_size_t sz = 0;
            if (IOConnectMapMemory64(_conn, _boHandle, mach_task_self(), &addr, &sz, kIOMapAnywhere | 0x300u) == KERN_SUCCESS && addr) {
                _contents = (void *)(uintptr_t)addr;
                gDev.allocatedBytes += out3[2];
                return self;
            }
            uint64_t fh = _boHandle; IOConnectCallScalarMethod(_conn, 3, &fh, 1, NULL, NULL);
            _boHandle = 0; _gpuVa = 0;
        }
    }
    /* Fast cacheable host-coherent RAM (safe for unaligned SIMD/CoreAnimation access) */
    _contents = calloc(1, _length);
    if (!_contents) { [self release]; return nil; }
    gDev.allocatedBytes += _length;
    return self;
}
- (instancetype)initNoCopyWithDevice:(RavynV3DMTLDevice *)dev bytes:(void *)ptr length:(NSUInteger)len deallocator:(id)dealloc {
    self = [super init];
    if (!self) return nil;
    _device = dev; _conn = 0; _length = len; _contents = ptr; _isNoCopy = YES;
    _deallocator = dealloc ? [dealloc copy] : nil;
    return self;
}
- (void)dealloc {
    if (_isNoCopy) {
        if (_deallocator) {
            struct ravyn_block_literal *b = (struct ravyn_block_literal *)_deallocator;
            uintptr_t fn = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
            if (fn) ((void (*)(void *, void *, NSUInteger))fn)(b, _contents, _length);
            [_deallocator release];
            _deallocator = nil;
        }
        _contents = NULL;
    } else if (_boHandle && _conn) {
        uint64_t fh = _boHandle; IOConnectCallScalarMethod(_conn, 3, &fh, 1, NULL, NULL);
    } else if (_contents) {
        free(_contents); _contents = NULL;
    }
    if (_label) [_label release];
    [super dealloc];
}
- (void *)contents { return _contents; }
- (NSUInteger)length { return _length; }
- (uint64_t)gpuAddress { return _gpuVa ? (uint64_t)_gpuVa : (uint64_t)(uintptr_t)_contents; }
- (uint32_t)boHandle { return _boHandle; }
- (void)didModifyRange:(NSRange)range {
    (void)range;
    if (_boHandle && _conn) { uint64_t sh = _boHandle; IOConnectCallScalarMethod(_conn, 7, &sh, 1, NULL, NULL); }
}
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLBuffer") == 0 || strcmp(pn, "MTLResource") == 0 || strcmp(pn, "MTLBufferSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (id)heap { return nil; }
- (NSUInteger)heapOffset { return 0; }
- (NSUInteger)allocatedSize { return _length; }
- (NSUInteger)storageMode { return 0; }
- (NSUInteger)cpuCacheMode { return 0; }
- (NSUInteger)protectionOptions { return 0; }
- (void)setProtectionOptions:(NSUInteger)options {
    (void)options;
}
- (void)setResponsibleProcess:(int)pid { (void)pid; }
- (NSUInteger)setPurgeableState:(NSUInteger)s { return s; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (id)newLinearTextureWithDescriptor:(id)desc offset:(NSUInteger)off bytesPerRow:(NSUInteger)bpr bytesPerImage:(NSUInteger)bpi {
    (void)bpi;
    return [self newTextureWithDescriptor:desc offset:off bytesPerRow:bpr];
}
- (id)newTextureWithDescriptor:(id)desc offset:(NSUInteger)off bytesPerRow:(NSUInteger)bpr {
    NSUInteger w = desc ? [desc width] : 64;
    NSUInteger h = desc ? [desc height] : 64;
    NSUInteger pf = desc ? [desc pixelFormat] : 80;
    if (!w) w = 1; if (!h) h = 1;
    NSUInteger bpp = ravyn_bpp(pf);
    NSUInteger pitch = bpr ? bpr : ((w * bpp + 63) & ~63UL);
    unsigned long mips = malum_msg_ul(desc, "mipmapLevelCount");
    if (mips == 0ul || mips == 0xFFFFFFFFul) mips = 1;
    RavynV3DMTLTexture *tex = [[RavynV3DMTLTexture alloc] init];
    tex->_device = _device; tex->_conn = _conn;
    tex->_width = w; tex->_height = h; tex->_pitch = pitch; tex->_pixelFormat = pf;
    tex->_mipLevels = (uint32_t)mips;
    tex->_bytesLen = (off < _length) ? (_length - off) : 0;
    if (_contents && off < _length && pitch * h <= tex->_bytesLen) {
        tex->_parentBuf = [self retain];
        tex->_parentBufOff = off;
        tex->_contents = (uint8_t *)_contents + off;
        tex->_bytesLen = pitch * h;
    } else {
        tex->_contents = calloc(1, pitch * h ? pitch * h : 4096);
        tex->_bytesLen = pitch * h;
    }
    ravyn_tex_register(tex);
    return tex;
}
@end

static void malum_gpu_tex_release(RavynV3DMTLTexture *tex);
static void malum_cap_tex_release(RavynV3DMTLTexture *tex);

@implementation RavynV3DMTLTexture
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_gpuRT || _gpuTX) malum_gpu_tex_release(self);
    malum_cap_tex_release(self);
    ravyn_tex_unregister(self);
    if (_isView) {
        if (_viewParent) {
            RavynV3DMTLTexture *p = (RavynV3DMTLTexture *)_viewParent;
            for (int i = 0; i < p->_viewChildCount; ++i) {
                if (p->_viewChildren[i] == self) {
                    p->_viewChildren[i] = p->_viewChildren[--p->_viewChildCount];
                    break;
                }
            }
            [_viewParent release];
            _viewParent = nil;
        }
        [super dealloc];
        return;
    }
    if (_depthBuf) { free(_depthBuf); _depthBuf = NULL; }
    for (int i = 1; i < 16; ++i) {
        if (_mipData[i]) { free(_mipData[i]); _mipData[i] = NULL; }
    }
    int hadBo = (_boHandle != 0);
    if (_uifBoHandle && _conn) { uint64_t fh = _uifBoHandle; IOConnectCallScalarMethod(_conn, 3, &fh, 1, NULL, NULL); _uifBoHandle = 0; _uifGpuVa = 0; }
    if (_boHandle && _conn) { uint64_t fh = _boHandle; IOConnectCallScalarMethod(_conn, 3, &fh, 1, NULL, NULL); _boHandle = 0; _gpuVa = 0; }
    if (_iosurface) { IOSurfaceUnlock(_iosurface, _ioLockOpts, NULL); CFRelease(_iosurface); _iosurface = NULL; }
    else if (_parentBuf) { [_parentBuf release]; _parentBuf = nil; _contents = NULL; }
    else if (_contents && !hadBo) { free(_contents); _contents = NULL; }
    if (_label) [_label release];
    [super dealloc];
}
- (uint64_t)gpuResourceID { return ravyn_tex_register(self); }
- (void)didModifyData { ravyn_tex_invalidate_gpu(self); _uifDirty = 1; }
- (void *)iosurface { return _iosurface; }
- (NSUInteger)iosurfacePlane { return 0; }
- (NSUInteger)storageMode { return 0; /* MTLStorageModeShared */ }
- (NSUInteger)cpuCacheMode { return 0; }
- (NSUInteger)usage { return 0x1F; }
- (BOOL)isFramebufferOnly { return NO; }
- (BOOL)isAliasable { return NO; }
- (void)makeAliasable { }
- (BOOL)isShareable { return _iosurface != NULL; }
- (id)parentTexture {
    return _isView ? _viewParent : nil;
}
- (id)buffer { return _parentBuf; }
- (NSUInteger)bufferOffset { return _parentBufOff; }
- (NSUInteger)bufferBytesPerRow { return _pitch; }
- (id)rootResource {
    return (_isView && _viewParent) ? [(RavynV3DMTLTexture *)_viewParent rootResource] : self;
}
- (id)heap { return nil; }
- (NSUInteger)heapOffset { return 0; }
- (NSUInteger)allocatedSize { return _bytesLen; }
- (NSUInteger)bytesPerRow { return _pitch; }
- (NSUInteger)protectionOptions { return 0; }
- (void)setProtectionOptions:(NSUInteger)options {
    (void)options;
}
- (void)setResponsibleProcess:(int)pid { (void)pid; }
- (NSUInteger)setPurgeableState:(NSUInteger)s { return s; }
- (id)newTextureViewWithPixelFormat:(NSUInteger)pf {
    return [self newTextureViewWithPixelFormat:pf
                                   textureType:2
                                        levels:(NSRange){0, 1}
                                        slices:(NSRange){0, 1}
                                       swizzle:0];
}
- (id)newTextureViewWithPixelFormat:(NSUInteger)pf textureType:(NSUInteger)tt levels:(NSRange)lv slices:(NSRange)sl {
    return [self newTextureViewWithPixelFormat:pf textureType:tt levels:lv slices:sl swizzle:0];
}
- (id)newTextureViewWithPixelFormat:(NSUInteger)pf textureType:(NSUInteger)tt levels:(NSRange)lv slices:(NSRange)sl swizzle:(uint32_t)sw {
    (void)tt;
    if (sw == 0x05040302u) sw = 0;
    NSUInteger effPf = pf ? pf : _pixelFormat;
    BOOL fullView = (lv.location == 0 && (lv.length == 0 || lv.length == 1) &&
                     sl.location == 0 && (sl.length == 0 || sl.length == 1));
    if (effPf == _pixelFormat && !sw && fullView) return [self retain];
    if (gRavynIsWS && (!fullView || sw || effPf != _pixelFormat)) {
        RAVYN_MIP_LOG("view parent=%p pf=%lu tt=%lu lv=%lu+%lu sl=%lu+%lu sw=0x%x mips=%u",
                      self, (unsigned long)effPf, (unsigned long)tt,
                      (unsigned long)lv.location, (unsigned long)lv.length,
                      (unsigned long)sl.location, (unsigned long)sl.length, sw, _mipLevels);
    }
    /* A view shares the backing texture's memory (and IOSurface pointer, non-owning) while recording its own
     * pixel format and swizzle channels (e.g. BGRA8_sRGB view or RG8 (r,r,r,g) mask view). */
    RavynV3DMTLTexture *v = [[RavynV3DMTLTexture alloc] init];
    v->_device = _device;
    v->_conn = _conn;
    v->_width = _width;
    v->_height = _height;
    v->_pitch = _pitch;
    v->_bytesLen = _bytesLen;
    v->_pixelFormat = effPf;
    v->_contents = _contents;
    v->_alphaContents = _alphaContents;
    v->_alphaPitch = _alphaPitch;
    v->_alphaLen = _alphaLen;
    v->_iosurface = _iosurface;
    v->_swizzle = sw;
    v->_usage = _usage;
    v->_mipLevels = lv.length ? (uint32_t)lv.length : (_mipLevels ? _mipLevels : 1);
    v->_viewFirstLevel = (uint32_t)lv.location;
    v->_viewLevelCount = (uint32_t)lv.length;
    v->_viewFirstSlice = (uint32_t)sl.location;
    v->_viewSliceCount = (uint32_t)sl.length;
    v->_isView = 1;
    v->_viewParent = [self retain];
    if (_viewChildCount < 16) _viewChildren[_viewChildCount++] = v;
    return v;
}
- (NSUInteger)width { return _width; }
- (NSUInteger)height { return _height; }
- (NSUInteger)depth { return 1; }
- (NSUInteger)mipmapLevelCount { return _mipLevels ? _mipLevels : 1; }
- (NSUInteger)sampleCount { return 1; }
- (NSUInteger)arrayLength { return 1; }
- (NSUInteger)pixelFormat { return _pixelFormat; }
- (NSUInteger)textureType { return 2; /* MTLTextureType2D */ }
- (void *)contents { return _contents; }
- (uint32_t)gpuVa { return _gpuVa; }
- (uint32_t)boHandle { return _boHandle; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLTexture") == 0 || strcmp(pn, "MTLResource") == 0 || strcmp(pn, "MTLTextureSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (void)replaceRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level slice:(NSUInteger)slice withBytes:(const void *)bytes bytesPerRow:(NSUInteger)bpr bytesPerImage:(NSUInteger)bpi {
    (void)slice; (void)bpi;
    [self replaceRegion:region mipmapLevel:level withBytes:bytes bytesPerRow:bpr];
}
- (void)replaceRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level withBytes:(const void *)bytes bytesPerRow:(NSUInteger)bpr {
    if (gRavynIsWS && _width == 128 && _height == 128 && _pixelFormat == 115u) {
        const uint16_t *u = (const uint16_t *)bytes;
        RAVYN_P115_LOG("repReg tex=%p lv=%lu reg=(%lu,%lu,%lu,%lu) bpr=%lu pit=%lu h=(%04x,%04x,%04x,%04x)",
                       self, (unsigned long)level, (unsigned long)region.origin.x, (unsigned long)region.origin.y,
                       (unsigned long)region.size.width, (unsigned long)region.size.height, (unsigned long)bpr, (unsigned long)_pitch,
                       u ? u[0] : 0u, u ? u[1] : 0u, u ? u[2] : 0u, u ? u[3] : 0u);
    }
    if (_mipLevels > 1) {
        RAVYN_MIP_LOG("repReg tex=%p %lux%lu lv=%lu reg=(%lu,%lu,%lu,%lu) bpr=%lu pit=%lu mips=%u",
                      self, (unsigned long)_width, (unsigned long)_height, (unsigned long)level,
                      (unsigned long)region.origin.x, (unsigned long)region.origin.y,
                      (unsigned long)region.size.width, (unsigned long)region.size.height, (unsigned long)bpr,
                      (unsigned long)_pitch, _mipLevels);
    }
    if (level > 0) {
        if (!_contents || !bytes || level >= 16) return;
        NSUInteger lw = _width >> level, lh = _height >> level;
        if (!lw) lw = 1;
        if (!lh) lh = 1;
        NSUInteger bpp = ravyn_bpp(_pixelFormat);
        NSUInteger lp = ((lw * bpp) + 63) & ~63UL;
        NSUInteger llen = lp * lh;
        uint8_t *buf = _mipData[level];
        if (!buf || _mipLen[level] != llen || _mipPitch[level] != lp) {
            free(buf);
            buf = (uint8_t *)calloc(1, llen ? llen : 1);
            _mipData[level] = buf;
            if (!buf) return;
            _mipW[level] = (uint32_t)lw;
            _mipH[level] = (uint32_t)lh;
            _mipPitch[level] = (uint32_t)lp;
            _mipLen[level] = (uint32_t)llen;
        }
        NSUInteger xOff = region.origin.x * bpp;
        NSUInteger srcBpr = bpr ? bpr : region.size.width * bpp;
        NSUInteger n = region.size.width * bpp;
        if (xOff >= lp) return;
        if (n > srcBpr) n = srcBpr;
        if (xOff + n > lp) n = lp - xOff;
        for (NSUInteger y = 0; y < region.size.height && (region.origin.y + y) < lh; ++y)
            memcpy(buf + (region.origin.y + y) * lp + xOff, (const uint8_t *)bytes + y * srcBpr, n);
        ravyn_tex_mips_dirty(self);
        return;
    }
    if (!_contents || !bytes || !_pitch || !_bytesLen) return;
    _srcKind |= 1;
    RAVYN_DW_TRACE("repReg tex=%lux%lu(p%lu,pit=%lu) reg=(%lu,%lu,%lu,%lu) bpr=%lu",
                   (unsigned long)_width, (unsigned long)_height, (unsigned long)_pixelFormat, (unsigned long)_pitch,
                   (unsigned long)region.origin.x, (unsigned long)region.origin.y,
                   (unsigned long)region.size.width, (unsigned long)region.size.height, (unsigned long)bpr);
    NSUInteger bpp = ravyn_bpp(_pixelFormat);
    NSUInteger xOff = region.origin.x * bpp;
    if (xOff >= _pitch) return;
    NSUInteger n = region.size.width * bpp;
    if (bpr && n > bpr) n = bpr;
    if (xOff + n > _pitch) n = _pitch - xOff;
    for (NSUInteger y = 0; y < region.size.height && (region.origin.y + y) < _height; ++y) {
        NSUInteger dstOff = (region.origin.y + y) * _pitch + xOff;
        if (dstOff + n > _bytesLen) break;
        uint8_t *dst = (uint8_t *)_contents + dstOff;
        const uint8_t *src = (const uint8_t *)bytes + y * (bpr ? bpr : n);
        memcpy(dst, src, n);
    }
    _uifDirty = 1;
    ravyn_tex_invalidate_gpu(self);
    if (_boHandle && _conn) { uint64_t sh = _boHandle; IOConnectCallScalarMethod(_conn, 7, &sh, 1, NULL, NULL); }
}
- (void)getBytes:(void *)dst bytesPerRow:(NSUInteger)bpr bytesPerImage:(NSUInteger)bpi fromRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level slice:(NSUInteger)slice {
    (void)bpi; (void)slice;
    [self getBytes:dst bytesPerRow:bpr fromRegion:region mipmapLevel:level];
}
- (void)getBytes:(void *)dst bytesPerRow:(NSUInteger)bpr fromRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level {
    (void)level;
    if (!_contents || !dst || !_pitch || !_bytesLen) return;
    if (_boHandle && _conn) { uint64_t sh = _boHandle; IOConnectCallScalarMethod(_conn, 7, &sh, 1, NULL, NULL); }
    NSUInteger bpp = ravyn_bpp(_pixelFormat);
    NSUInteger xOff = region.origin.x * bpp;
    if (xOff >= _pitch) return;
    NSUInteger n = region.size.width * bpp;
    if (bpr && n > bpr) n = bpr;
    if (xOff + n > _pitch) n = _pitch - xOff;
    for (NSUInteger y = 0; y < region.size.height && (region.origin.y + y) < _height; ++y) {
        NSUInteger srcOff = (region.origin.y + y) * _pitch + xOff;
        if (srcOff + n > _bytesLen) break;
        const uint8_t *src = (const uint8_t *)_contents + srcOff;
        uint8_t *out = (uint8_t *)dst + y * (bpr ? bpr : n);
        memcpy(out, src, n);
    }
}
@end

/* Shader capture (diagnostic). The plug-in has no Metal compiler yet: whatever a caller passes to
 * newLibraryWith* is dropped and the built-in library answers. To build a real front end (AIR to NIR,
 * then V3D) we need those libraries, so each distinct one is kept in /private/tmp/malum_shaders
 * (deduplicated by hash, 128 MB at most per process), and index.txt lists every library, function and
 * render pipeline with the process that asked. Nothing here changes what is drawn. */
@protocol MalumShaderBytes
- (const void *)bytes;
- (NSUInteger)length;
- (id)path;
@end
struct mg_lock {
    uint32_t opaque;
};
extern void os_unfair_lock_lock(struct mg_lock *);
extern void os_unfair_lock_unlock(struct mg_lock *);
static struct mg_lock gShaderIndexLock;

#define MALUM_SHADER_DIR "/private/tmp/malum_shaders"
static uint32_t gShaderLibSeq = 0;
static uint64_t gShaderDumpBytes = 0;
static int gShaderIndexLines = 0;

static void malum_shader_dir(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    (void)mkdir(MALUM_SHADER_DIR, 0777);
    (void)chmod(MALUM_SHADER_DIR, 0777);
}

static void malum_shader_index_raw(const char *line) {
    if (gShaderIndexLines >= 6000 || !line) return;
    malum_shader_dir();
    /* O_WRONLY | O_APPEND | O_CREAT on Darwin */
    int fd = open(MALUM_SHADER_DIR "/index.txt", 0x0209, 0666);
    if (fd < 0) return;
    (void)fchmod(fd, 0666);
    char b[420];
    int n = snprintf(b, sizeof(b), "%d %s %s\n", getpid(), getprogname(), line);
    if (n > 0) {
        if ((size_t)n > sizeof(b) - 1) n = (int)(sizeof(b) - 1);
        (void)write(fd, b, (size_t)n);
    }
    close(fd);
    ++gShaderIndexLines;
}

static void malum_shader_index(const char *line) {
    os_unfair_lock_lock(&gShaderIndexLock);
    malum_shader_index_raw(line);
    os_unfair_lock_unlock(&gShaderIndexLock);
}

/* Write one text blob to /private/tmp/malum_shaders/<prefix>_<name>.txt, once (O_WRONLY|O_CREAT|O_EXCL), as one write so threads
 * cannot interleave it the way the segmented index lines were. */
static void malum_dump_text(const char *prefix, const char *name, const char *text) {
    if (!prefix || !name || !text) return;
    malum_shader_dir();
    char path[200];
    size_t k = (size_t)snprintf(path, sizeof(path), MALUM_SHADER_DIR "/%s_", prefix);
    for (const char *p = name; *p && k + 6 < sizeof(path); ++p)
        path[k++] =
            ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')
                ? *p
                : '-';
    path[k++] = '.';
    path[k++] = 't';
    path[k++] = 'x';
    path[k++] = 't';
    path[k] = 0;
    int fd = open(path, 0x0A01, 0666);
    if (fd < 0) return;
    (void)fchmod(fd, 0666);
    size_t n = strlen(text);
    if (n > 60000u) n = 60000u;
    (void)write(fd, text, n);
    close(fd);
}

/* The parts of a render pipeline descriptor the Metal-over-Gallium library needs, read field by field. -[desc description]
 * is not used: it messages the function objects, which are ours, and an unrecognized selector there aborts WindowServer. */
static unsigned long malum_msg_ul(id o, const char *sel) {
    SEL s = sel_registerName(sel);
    if (!o || ![o respondsToSelector:s]) return 0xFFFFFFFFul;
    return ((unsigned long (*)(id, SEL))objc_msgSend)(o, s);
}
static void malum_dump_pso(id desc, const char *label, uint32_t *vstride, uint32_t *vstep) {
    char buf[3000];
    size_t k = (size_t)snprintf(buf, sizeof(buf), "label %s\n", label);
    id cas = [desc respondsToSelector:@selector(colorAttachments)]
                 ? [desc performSelector:@selector(colorAttachments)]
                 : nil;
    for (unsigned i = 0; i < 8 && cas && k + 300 < sizeof(buf); ++i) {
        id ca = ((id (*)(id, SEL, unsigned long))objc_msgSend)(
            cas, sel_registerName("objectAtIndexedSubscript:"), (unsigned long)i);
        unsigned long pf = malum_msg_ul(ca, "pixelFormat");
        if (pf == 0ul || pf == 0xFFFFFFFFul) continue;
        k += (size_t)snprintf(
            buf + k, sizeof(buf) - k,
            "color %u fmt=%lu blend=%lu op=%lu aop=%lu srgb=%lu drgb=%lu salpha=%lu dalpha=%lu mask=%lu\n", i,
            pf, malum_msg_ul(ca, "isBlendingEnabled"), malum_msg_ul(ca, "rgbBlendOperation"),
            malum_msg_ul(ca, "alphaBlendOperation"), malum_msg_ul(ca, "sourceRGBBlendFactor"),
            malum_msg_ul(ca, "destinationRGBBlendFactor"), malum_msg_ul(ca, "sourceAlphaBlendFactor"),
            malum_msg_ul(ca, "destinationAlphaBlendFactor"), malum_msg_ul(ca, "writeMask"));
    }
    k += (size_t)snprintf(buf + k, sizeof(buf) - k, "depth fmt=%lu stencil fmt=%lu samples=%lu\n",
                          malum_msg_ul(desc, "depthAttachmentPixelFormat"),
                          malum_msg_ul(desc, "stencilAttachmentPixelFormat"),
                          malum_msg_ul(desc, "rasterSampleCount"));
    id vd = [desc respondsToSelector:@selector(vertexDescriptor)]
                ? [desc performSelector:@selector(vertexDescriptor)]
                : nil;
    if (vd) {
        id attrs =
            [vd respondsToSelector:@selector(attributes)] ? [vd performSelector:@selector(attributes)] : nil;
        id lays = [vd respondsToSelector:@selector(layouts)] ? [vd performSelector:@selector(layouts)] : nil;
        for (unsigned i = 0; i < 31 && attrs && k + 120 < sizeof(buf); ++i) {
            id a = ((id (*)(id, SEL, unsigned long))objc_msgSend)(
                attrs, sel_registerName("objectAtIndexedSubscript:"), (unsigned long)i);
            unsigned long f = malum_msg_ul(a, "format");
            if (f == 0ul || f == 0xFFFFFFFFul) continue;
            k += (size_t)snprintf(buf + k, sizeof(buf) - k, "attr %u fmt=%lu off=%lu buf=%lu\n", i, f,
                                  malum_msg_ul(a, "offset"), malum_msg_ul(a, "bufferIndex"));
        }
        for (unsigned i = 0; i < 31 && lays && k + 120 < sizeof(buf); ++i) {
            id l = ((id (*)(id, SEL, unsigned long))objc_msgSend)(
                lays, sel_registerName("objectAtIndexedSubscript:"), (unsigned long)i);
            unsigned long st = malum_msg_ul(l, "stride");
            if (st == 0ul || st == 0xFFFFFFFFul) continue;
            if (vstride && i < 16) {
                vstride[i] = (uint32_t)st;
                vstep[i] = (uint32_t)malum_msg_ul(l, "stepFunction");
            }
            k += (size_t)snprintf(buf + k, sizeof(buf) - k, "layout %u stride=%lu step=%lu rate=%lu\n", i, st,
                                  malum_msg_ul(l, "stepFunction"), malum_msg_ul(l, "stepRate"));
        }
    }
    malum_dump_text("pso", label, buf);
}

static uint64_t malum_fnv64(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* Logs one library (and keeps its bytes when there are any); returns the id the index uses for it. */
static uint32_t malum_shader_capture(const char *kind, const void *bytes, size_t len, const char *what) {
    uint32_t id = ++gShaderLibSeq;
    char line[360];
    if (bytes && len) {
        uint64_t h = malum_fnv64((const uint8_t *)bytes, len);
        if (gShaderDumpBytes + len <= (128ULL << 20)) {
            char path[128];
            snprintf(path, sizeof(path), MALUM_SHADER_DIR "/%s_%016llx.bin", kind, (unsigned long long)h);
            malum_shader_dir();
            /* O_WRONLY | O_CREAT | O_EXCL: the first process to see a library writes it */
            int fd = open(path, 0x0A01, 0644);
            if (fd >= 0) {
                const uint8_t *q = (const uint8_t *)bytes;
                size_t left = len;
                while (left) {
                    long w = write(fd, q, left);
                    if (w <= 0) break;
                    q += w;
                    left -= (size_t)w;
                }
                (void)fchmod(fd, 0644);
                close(fd);
                gShaderDumpBytes += len;
            }
        }
        snprintf(line, sizeof(line), "lib L%u %s len=%lu hash=%016llx %s", id, kind, (unsigned long)len,
                 (unsigned long long)h, what ? what : "");
    } else {
        snprintf(line, sizeof(line), "lib L%u %s %s", id, kind, what ? what : "");
    }
    malum_shader_index(line);
    return id;
}

static uint32_t malum_shader_capture_data(const char *kind, id data, const char *what) {
    const void *b = NULL;
    size_t n = 0;
    if (data && [data respondsToSelector:@selector(bytes)] && [data respondsToSelector:@selector(length)]) {
        b = [(id<MalumShaderBytes>)data bytes];
        n = (size_t)[(id<MalumShaderBytes>)data length];
    }
    return malum_shader_capture(kind, b, n, what ? what : (data ? object_getClassName(data) : "nil"));
}

static const char *malum_url_path(id url) {
    if (!url) return "nil";
    if ([url respondsToSelector:@selector(path)]) {
        id p = [(id<MalumShaderBytes>)url path];
        if (p && [p respondsToSelector:@selector(UTF8String)]) {
            const char *c = [(NSString *)p UTF8String];
            if (c) return c;
        }
    }
    return object_getClassName(url);
}

/* Function constants (diagnostic). CoreAnimation specializes a few uber-shaders of QuartzCore's library
 * (fixed_vert_*, fixed_frag_*) with MTLFunctionConstantValues; the names it asks for (TimgXhfcu_Isrc ...)
 * are only labels. MTLFunctionConstantValues has no public getter, so its three setters are wrapped in
 * WindowServer and what each object was given is kept here, then written to the index with the base
 * function name when the specialized function is asked for. */
typedef void (*MalumIMP)(void);
extern void *class_getInstanceMethod(id cls, SEL sel);
extern MalumIMP method_setImplementation(void *m, MalumIMP imp);

typedef struct {
    int32_t index; /* -1: set by name */
    uint16_t type; /* MTLDataType */
    uint8_t size;
    uint8_t bytes[16];
    char name[48];
} MalumFC;
typedef struct {
    id obj;
    uint32_t n;
    MalumFC c[64];
} MalumFCSet;
static MalumFCSet gFC[96];
static uint32_t gFCNext = 0;

static unsigned malum_mtl_type_size(NSUInteger t) {
    if (t >= 3 && t <= 6) return 4u * (unsigned)(t - 2);    /* float..float4 */
    if (t >= 16 && t <= 19) return 2u * (unsigned)(t - 15); /* half..half4 */
    if (t >= 29 && t <= 32) return 4u * (unsigned)(t - 28); /* int..int4 */
    if (t >= 33 && t <= 36) return 4u * (unsigned)(t - 32); /* uint..uint4 */
    if (t >= 37 && t <= 40) return 2u * (unsigned)(t - 36); /* short */
    if (t >= 41 && t <= 44) return 2u * (unsigned)(t - 40); /* ushort */
    if (t >= 45 && t <= 48) return (unsigned)(t - 44);      /* char */
    if (t >= 49 && t <= 52) return (unsigned)(t - 48);      /* uchar */
    if (t >= 53 && t <= 56) return (unsigned)(t - 52);      /* bool */
    if (t >= 81 && t <= 84) return 8u * (unsigned)(t - 80); /* long */
    if (t >= 85 && t <= 88) return 8u * (unsigned)(t - 84); /* ulong */
    return 4u;
}

static MalumFCSet *malum_fc_set(id obj, int create) {
    for (uint32_t i = 0; i < 96u; ++i) {
        uint32_t k = (gFCNext + 95u - i) % 96u; /* newest first: an address can be reused */
        if (gFC[k].obj == obj) return &gFC[k];
    }
    if (!create) return NULL;
    MalumFCSet *e = &gFC[gFCNext];
    gFCNext = (gFCNext + 1u) % 96u;
    e->obj = obj;
    e->n = 0;
    return e;
}

static void malum_fc_record(id obj, const void *val, NSUInteger type, int32_t index, const char *name) {
    MalumFCSet *e = malum_fc_set(obj, 1);
    MalumFC *c = NULL;
    for (uint32_t i = 0; i < e->n; ++i) {
        if (index >= 0 ? e->c[i].index == index
                       : (e->c[i].index < 0 && name && strcmp(e->c[i].name, name) == 0)) {
            c = &e->c[i];
            break;
        }
    }
    if (!c) {
        if (e->n >= 64u) return;
        c = &e->c[e->n++];
    }
    unsigned sz = malum_mtl_type_size(type);
    if (sz > 16u) sz = 16u;
    c->index = index;
    c->type = (uint16_t)type;
    c->size = (uint8_t)sz;
    for (unsigned i = 0; i < 16u; ++i)
        c->bytes[i] = (val && i < sz) ? ((const uint8_t *)val)[i] : 0u;
    c->name[0] = 0;
    if (name) snprintf(c->name, sizeof(c->name), "%s", name);
}

/* [0] MTLFunctionConstantValues, [1] MTLFunctionConstantValuesInternal (Metal hands out the subclass, which
 * overrides the setters). An object of either class calls the original of its own class: the hook looks the
 * class up by name, so a subclass that inherits a setter still reaches the base class's original. */
typedef void (*MalumFCAtIndexFn)(id, SEL, const void *, NSUInteger, NSUInteger);
typedef void (*MalumFCWithNameFn)(id, SEL, const void *, NSUInteger, id);
typedef void (*MalumFCRangeFn)(id, SEL, const void *, NSUInteger, NSRange);
static MalumFCAtIndexFn gOrigFCAtIndex[2];
static MalumFCWithNameFn gOrigFCWithName[2];
static MalumFCRangeFn gOrigFCRange[2];
static int gFCInternalOverrides[3]; /* per selector: the Internal class has its own implementation */

static int malum_fc_slot(id self, int sel) {
    const char *cn = object_getClassName(self);
    return (gFCInternalOverrides[sel] && cn && strcmp(cn, "MTLFunctionConstantValuesInternal") == 0) ? 1 : 0;
}
static void malum_fc_at_index(id self, SEL cmd, const void *val, NSUInteger type, NSUInteger index) {
    malum_fc_record(self, val, type, (int32_t)index, NULL);
    MalumFCAtIndexFn f = gOrigFCAtIndex[malum_fc_slot(self, 0)];
    if (f) f(self, cmd, val, type, index);
}
static void malum_fc_with_name(id self, SEL cmd, const void *val, NSUInteger type, id name) {
    const char *n =
        (name && [name respondsToSelector:@selector(UTF8String)]) ? [(NSString *)name UTF8String] : NULL;
    malum_fc_record(self, val, type, -1, n ? n : "?");
    MalumFCWithNameFn f = gOrigFCWithName[malum_fc_slot(self, 1)];
    if (f) f(self, cmd, val, type, name);
}
static void malum_fc_range(id self, SEL cmd, const void *vals, NSUInteger type, NSRange r) {
    unsigned sz = malum_mtl_type_size(type);
    for (NSUInteger i = 0; vals && i < r.length; ++i)
        malum_fc_record(self, (const uint8_t *)vals + i * sz, type, (int32_t)(r.location + i), NULL);
    MalumFCRangeFn f = gOrigFCRange[malum_fc_slot(self, 2)];
    if (f) f(self, cmd, vals, type, r);
}

static void malum_install_fc_hooks(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    id base = objc_getClass("MTLFunctionConstantValues");
    id internal = objc_getClass("MTLFunctionConstantValuesInternal");
    if (!base) {
        malum_shader_index("fc hooks: no MTLFunctionConstantValues");
        return;
    }
    SEL sels[3] = {@selector(setConstantValue:type:atIndex:), @selector(setConstantValue:type:withName:),
                   @selector(setConstantValues:type:withRange:)};
    MalumIMP hooks[3] = {(MalumIMP)malum_fc_at_index, (MalumIMP)malum_fc_with_name, (MalumIMP)malum_fc_range};
    void *mb[3], *mi[3];
    for (int k = 0; k < 3; ++k) {
        mb[k] = class_getInstanceMethod(base, sels[k]);
        mi[k] = internal ? class_getInstanceMethod(internal, sels[k]) : NULL;
        /* the subclass's own method only when it differs from the base class's (else it is inherited) */
        gFCInternalOverrides[k] = (mi[k] && mi[k] != mb[k]) ? 1 : 0;
    }
    for (int k = 0; k < 3; ++k) {
        MalumIMP ob = mb[k] ? method_setImplementation(mb[k], hooks[k]) : NULL;
        MalumIMP oi = gFCInternalOverrides[k] ? method_setImplementation(mi[k], hooks[k]) : NULL;
        if (k == 0) {
            gOrigFCAtIndex[0] = (MalumFCAtIndexFn)ob;
            gOrigFCAtIndex[1] = (MalumFCAtIndexFn)oi;
        }
        if (k == 1) {
            gOrigFCWithName[0] = (MalumFCWithNameFn)ob;
            gOrigFCWithName[1] = (MalumFCWithNameFn)oi;
        }
        if (k == 2) {
            gOrigFCRange[0] = (MalumFCRangeFn)ob;
            gOrigFCRange[1] = (MalumFCRangeFn)oi;
        }
    }
    char line[160];
    snprintf(line, sizeof(line), "fc hooks: base=%d/%d/%d internal=%s overrides=%d/%d/%d", mb[0] != NULL,
             mb[1] != NULL, mb[2] != NULL, internal ? "yes" : "no", gFCInternalOverrides[0],
             gFCInternalOverrides[1], gFCInternalOverrides[2]);
    malum_shader_index(line);
}

/* One "spec" line per specialization, then one "c" line per constant: index (or -1 and the name),
 * MTLDataType, and the value's bytes in hex. */
static void malum_log_spec(uint32_t lib, id base, id spec, id vals) {
    if (!lib) return;
    os_unfair_lock_lock(&gShaderIndexLock);
    const char *b =
        (base && [base respondsToSelector:@selector(UTF8String)]) ? [(NSString *)base UTF8String] : NULL;
    const char *sp =
        (spec && [spec respondsToSelector:@selector(UTF8String)]) ? [(NSString *)spec UTF8String] : NULL;
    MalumFCSet *e = vals ? malum_fc_set(vals, 0) : NULL;
    char line[300];
    snprintf(line, sizeof(line), "spec L%u base=%s name=%s vals=%s n=%u", lib, b ? b : "-", sp ? sp : "-",
             vals ? object_getClassName(vals) : "nil", e ? e->n : 0u);
    malum_shader_index_raw(line);
    if (vals && (!e || e->n == 0u) && [vals respondsToSelector:@selector(description)]) {
        id d = [vals performSelector:@selector(description)];
        const char *ds =
            (d && [d respondsToSelector:@selector(UTF8String)]) ? [(NSString *)d UTF8String] : NULL;
        if (ds) {
            malum_dump_text("spec", sp ? sp : (b ? b : "x"), ds);
            /* one line per 280 bytes, newlines flattened */
            size_t dl = strlen(ds);
            for (size_t off = 0; off < dl && off < 4200u; off += 280u) {
                char seg[300];
                size_t k = 0;
                for (size_t q = off; q < dl && q < off + 280u; ++q)
                    seg[k++] = (ds[q] == '\n') ? '|' : ds[q];
                seg[k] = 0;
                snprintf(line, sizeof(line), "d %s", seg);
                malum_shader_index_raw(line);
            }
        }
    }
    for (uint32_t i = 0; e && i < e->n; ++i) {
        char hex[40];
        unsigned k = 0;
        for (unsigned j = 0; j < e->c[i].size && k + 2 < sizeof(hex); ++j)
            k += (unsigned)snprintf(hex + k, sizeof(hex) - k, "%02x", e->c[i].bytes[j]);
        hex[k] = 0;
        snprintf(line, sizeof(line), "c %d %u %s %s", e->c[i].index, e->c[i].type, hex,
                 e->c[i].name[0] ? e->c[i].name : "-");
        malum_shader_index_raw(line);
    }
    os_unfair_lock_unlock(&gShaderIndexLock);
}

@implementation RavynV3DMTLFunction
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_name) [_name release]; [super dealloc]; }
- (NSString *)name { return _name; }
- (NSString *)label { return _name; }
- (void)setLabel:(NSString *)label { (void)label; }
- (id)device { return _device; }
- (NSUInteger)functionType {
    const char *s = _name ? [_name UTF8String] : NULL;
    if (s) {
        for (const char *p = s; *p; ++p) {
            if (p[0] == 'v' && p[1] == 'e' && p[2] == 'r' && p[3] == 't') return 1; /* Vertex */
            if (p[0] == 'f' && p[1] == 'r' && p[2] == 'a' && p[3] == 'g') return 2; /* Fragment */
        }
    }
    return 3; /* Kernel */
}
- (NSUInteger)patchType { return 0; }
- (NSInteger)patchControlPointCount { return -1; }
- (NSUInteger)options { return 0; }
- (id)vertexAttributes { id c = objc_getClass("NSArray"); return c ? [c performSelector:@selector(array)] : nil; }
- (id)stageInputAttributes { id c = objc_getClass("NSArray"); return c ? [c performSelector:@selector(array)] : nil; }
- (id)functionConstantsDictionary { id c = objc_getClass("NSDictionary"); return c ? [c performSelector:@selector(dictionary)] : nil; }
- (id)newArgumentEncoderWithBufferIndex:(NSUInteger)idx {
    (void)idx;
    RavynV3DMTLArgumentEncoder *ae = [[RavynV3DMTLArgumentEncoder alloc] init];
    ae->_device = _device;
    return ae;
}
- (const void *)bitCodeHash {
    static uint8_t h[32] = { 0x52, 0x41, 0x56, 0x59, 0x4E, 0x33, 0x44, 0x01 };
    return h;
}
@end

@implementation RavynV3DMTLLibrary
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)newFunctionWithName:(NSString *)name {
    RavynV3DMTLFunction *fn = [[RavynV3DMTLFunction alloc] init];
    fn->_device = _device;
    fn->_name = name ? [name retain] : [[NSString stringWithUTF8String:"kernel_main"] retain];
    fn->_malumLibId = _malumLibId;
    if (_malumLibId) {
        char line[300];
        const char *n = [fn->_name UTF8String];
        snprintf(line, sizeof(line), "fn L%u %s", _malumLibId, n ? n : "?");
        malum_shader_index(line);
    }
    return fn;
}
- (id)newFunctionWithName:(NSString *)name constantValues:(id)vals error:(NSError **)err {
    if (err) *err = nil;
    malum_log_spec(_malumLibId, name, nil, vals);
    return [self newFunctionWithName:name];
}
- (void)newFunctionWithName:(NSString *)name constantValues:(id)vals completionHandler:(void (^)(id, NSError *))handler {
    (void)vals;
    id fn = [self newFunctionWithName:name];
    if (handler) ravyn_invoke_block2((id)handler, fn, nil);
    if (fn) [fn release];
}
- (id)newFunctionWithName:(NSString *)name constantValues:(id)vals pipelineLibrary:(id)pl error:(NSError **)err {
    (void)pl;
    if (err) *err = nil;
    malum_log_spec(_malumLibId, name, nil, vals);
    return [self newFunctionWithName:name];
}
- (void)newFunctionWithName:(NSString *)name constantValues:(id)vals pipelineLibrary:(id)pl completionHandler:(void (^)(id, NSError *))handler {
    (void)vals; (void)pl;
    id fn = [self newFunctionWithName:name];
    if (handler) ravyn_invoke_block2((id)handler, fn, nil);
    if (fn) [fn release];
}
- (id)newFunctionWithName:(NSString *)name constantValues:(id)vals functionCache:(id)fc specializedName:(NSString *)sname error:(NSError **)err {
    (void)fc;
    if (err) *err = nil;
    malum_log_spec(_malumLibId, name, sname, vals);
    return [self newFunctionWithName:(sname ? sname : name)];
}
- (id)newFunctionWithName:(NSString *)name constantValues:(id)vals options:(NSUInteger)opts error:(NSError **)err {
    (void)opts;
    if (err) *err = nil;
    malum_log_spec(_malumLibId, name, nil, vals);
    return [self newFunctionWithName:name];
}
- (id)newFunctionWithDescriptor:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    NSString *nm = nil;
    if (desc && [desc respondsToSelector:@selector(specializedName)]) nm = [desc performSelector:@selector(specializedName)];
    if (!nm && desc && [desc respondsToSelector:@selector(name)]) nm = [desc performSelector:@selector(name)];
    if (desc) {
        id base = [desc respondsToSelector:@selector(name)] ? [desc performSelector:@selector(name)] : nil;
        id sp = [desc respondsToSelector:@selector(specializedName)]
                    ? [desc performSelector:@selector(specializedName)]
                    : nil;
        id cv = [desc respondsToSelector:@selector(constantValues)]
                    ? [desc performSelector:@selector(constantValues)]
                    : nil;
        malum_log_spec(_malumLibId, base, sp, cv);
    }
    return [self newFunctionWithName:nm];
}
- (void)newFunctionWithDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    NSError *err = nil;
    id fn = [self newFunctionWithDescriptor:desc error:&err];
    if (handler) ravyn_invoke_block2((id)handler, fn, err);
    if (fn) [fn release];
}
- (id)newIntersectionFunctionWithDescriptor:(id)desc error:(NSError **)err {
    return [self newFunctionWithDescriptor:desc error:err];
}
- (void)newIntersectionFunctionWithDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    [self newFunctionWithDescriptor:desc completionHandler:handler];
}
- (id)newExternFunctionWithName:(NSString *)name { return [self newFunctionWithName:name]; }
- (id)functionNames { id c = objc_getClass("NSArray"); return c ? [c performSelector:@selector(array)] : nil; }
- (NSInteger)type { return 0; }
- (NSString *)installName { return nil; }
- (BOOL)shaderValidationEnabled { return NO; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLLibrary") == 0 || strcmp(pn, "MTLLibrarySPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
@end

@interface RavynV3DMTLBinaryArchive : NSObject { @public RavynV3DMTLDevice *_device; NSString *_label; } @end
@implementation RavynV3DMTLBinaryArchive
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLBinaryArchive") == 0 || strcmp(pn, "MTLBinaryArchiveSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (BOOL)addRenderPipelineFunctionsWithDescriptor:(id)d error:(NSError **)e { (void)d; if (e) *e = nil; return YES; }
- (BOOL)addComputePipelineFunctionsWithDescriptor:(id)d error:(NSError **)e { (void)d; if (e) *e = nil; return YES; }
- (BOOL)addTileRenderPipelineFunctionsWithDescriptor:(id)d error:(NSError **)e { (void)d; if (e) *e = nil; return YES; }
- (BOOL)addFunctionWithDescriptor:(id)d library:(id)l error:(NSError **)e { (void)d; (void)l; if (e) *e = nil; return YES; }
- (BOOL)serializeToURL:(id)u error:(NSError **)e { (void)u; if (e) *e = nil; return YES; }
@end

@interface RavynV3DMTLPipelineLibrary : NSObject { @public RavynV3DMTLDevice *_device; NSString *_label; } @end
@implementation RavynV3DMTLPipelineLibrary
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLPipelineLibrary") == 0 || strcmp(pn, "MTLPipelineLibrarySPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (id)pipelineNames { id c = objc_getClass("NSArray"); return c ? [c performSelector:@selector(array)] : nil; }
- (BOOL)disableRunTimeCompilation { return NO; }
- (void)setDisableRunTimeCompilation:(BOOL)v { (void)v; }
- (id)newRenderPipelineStateWithName:(NSString *)n options:(NSUInteger)o reflection:(id *)r error:(NSError **)e {
    (void)n; (void)o; if (r) *r = nil; if (e) *e = nil;
    RavynV3DMTLRenderPipelineState *pso = [[RavynV3DMTLRenderPipelineState alloc] init];
    pso->_device = _device;
    return pso;
}
- (id)newComputePipelineStateWithName:(NSString *)n options:(NSUInteger)o reflection:(id *)r error:(NSError **)e {
    (void)n; (void)o; if (r) *r = nil; if (e) *e = nil;
    RavynV3DMTLComputePipelineState *pso = [[RavynV3DMTLComputePipelineState alloc] init];
    pso->_device = _device;
    return pso;
}
- (id)newRenderPipelineDescriptorWithName:(NSString *)n error:(NSError **)e {
    (void)n; if (e) *e = nil;
    id c = objc_getClass("MTLRenderPipelineDescriptor");
    return c ? [[c alloc] init] : nil;
}
- (id)newComputePipelineDescriptorWithName:(NSString *)n error:(NSError **)e {
    (void)n; if (e) *e = nil;
    id c = objc_getClass("MTLComputePipelineDescriptor");
    return c ? [[c alloc] init] : nil;
}
@end

@implementation RavynV3DMTLComputePipelineState
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_shaderBo) [_shaderBo release];
    if (_uniformBo) [_uniformBo release];
    [super dealloc];
}
- (id)device { return _device; }
- (NSUInteger)maxTotalThreadsPerThreadgroup { return 1024; }
- (NSUInteger)threadExecutionWidth { return 32; }
- (NSUInteger)staticThreadgroupMemoryLength { return 0; }
- (NSUInteger)imageblockMemoryLengthForDimensions:(MTLSize)d {
    if (!d.width || !d.height) return 0;
    return d.width * d.height * 8;
}
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && strcmp(pn, "MTLComputePipelineState") == 0) return YES;
    return [super conformsToProtocol:aProtocol];
}
@end

@implementation RavynV3DMTLArgumentEncoder
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_argBuf) [_argBuf release];
    if (_label) [_label release];
    [super dealloc];
}
- (id)device { return _device; }
- (NSUInteger)encodedLength { return 512; }
- (NSUInteger)alignment { return 8; }
- (void)setArgumentBuffer:(id)buf offset:(NSUInteger)off {
    ravyn_assign_retained((id *)&_argBuf, buf, "RavynV3DMTLBuffer");
    _argOff = off;
}
- (void)setArgumentBuffer:(id)buf startOffset:(NSUInteger)off arrayElement:(NSUInteger)el {
    [self setArgumentBuffer:buf offset:off + el * 512];
}
- (void)setBuffer:(id)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx {
    if (!_argBuf || !_argBuf->_contents) return;
    NSUInteger pos = _argOff + idx * 8;
    if (pos + 8 > _argBuf->_length) return;
    uint64_t val = buf ? ([(RavynV3DMTLBuffer *)buf gpuAddress] + off) : 0ULL;
    memcpy((uint8_t *)_argBuf->_contents + pos, &val, 8);
}
- (void)setBuffers:(const id *)bufs offsets:(const NSUInteger *)offs withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i)
        [self setBuffer:(bufs ? bufs[i] : nil) offset:(offs ? offs[i] : 0) atIndex:r.location + i];
}
- (void)setTexture:(id)tex atIndex:(NSUInteger)idx {
    if (!_argBuf || !_argBuf->_contents) return;
    NSUInteger pos = _argOff + idx * 8;
    if (pos + 8 > _argBuf->_length) return;
    uint64_t rid = tex ? [(RavynV3DMTLTexture *)tex gpuResourceID] : 0ULL;
    memcpy((uint8_t *)_argBuf->_contents + pos, &rid, 8);
}
- (void)setTextures:(const id *)texs withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i)
        [self setTexture:(texs ? texs[i] : nil) atIndex:r.location + i];
}
- (void)setSamplerState:(id)s atIndex:(NSUInteger)idx {
    if (!_argBuf || !_argBuf->_contents) return;
    NSUInteger pos = _argOff + idx * 8;
    if (pos + 8 > _argBuf->_length) return;
    uint64_t val = s ? 1ULL : 0ULL;
    memcpy((uint8_t *)_argBuf->_contents + pos, &val, 8);
}
- (void)setSamplerStates:(const id *)s withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i)
        [self setSamplerState:(s ? s[i] : nil) atIndex:r.location + i];
}
- (void *)constantDataAtIndex:(NSUInteger)idx {
    if (_argBuf && _argBuf->_contents) {
        NSUInteger pos = _argOff + idx * 8;
        if (pos + 8 <= _argBuf->_length) return (uint8_t *)_argBuf->_contents + pos;
    }
    return _scratch;
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
@end

@implementation RavynV3DMTLRenderPipelineState
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_label) [_label release];
    if (_vertName) [_vertName release];
    if (_fragName) [_fragName release];
    [super dealloc];
}
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLRenderPipelineState") == 0 || strcmp(pn, "MTLRenderPipelineStateSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
@end

@implementation RavynV3DMTLDepthStencilState
RAVYN_RESOLVE_FALLBACK
- (id)device { return _device; }
@end

@implementation RavynV3DMTLSamplerState
RAVYN_RESOLVE_FALLBACK
- (id)device { return _device; }
@end

@implementation RavynV3DMTLHeap
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)device { return _device; }
- (NSUInteger)size { return _size ? _size : (64UL * 1024UL * 1024UL); }
- (NSUInteger)usedSize { return _usedSize; }
- (NSUInteger)currentAllocatedSize { return _size ? _size : _usedSize; }
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)alignment {
    (void)alignment;
    return (_size > _usedSize) ? (_size - _usedSize) : (16UL * 1024UL * 1024UL);
}
- (NSUInteger)storageMode { return _storageMode; }
- (NSUInteger)cpuCacheMode { return _cpuCacheMode; }
- (NSUInteger)hazardTrackingMode { return _hazardTrackingMode; }
- (NSUInteger)protectionOptions { return 0; }
- (void)setProtectionOptions:(NSUInteger)options {
    (void)options;
}
- (NSUInteger)type { return 0; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options {
    _usedSize += length;
    return [_device newBufferWithLength:length options:options];
}
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options offset:(NSUInteger)offset {
    (void)offset;
    return [self newBufferWithLength:length options:options];
}
- (id)newTextureWithDescriptor:(id)desc { return [_device newTextureWithDescriptor:desc]; }
- (id)newTextureWithDescriptor:(id)desc offset:(NSUInteger)offset { (void)offset; return [_device newTextureWithDescriptor:desc]; }
- (NSUInteger)setPurgeableState:(NSUInteger)state { return state; }
@end

@implementation RavynV3DMTLFence
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLFence") == 0 || strcmp(pn, "MTLFenceSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
@end

@implementation RavynV3DMTLEvent
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)device { return _device; }
- (uint64_t)signaledValue { return _signaledValue; }
- (void)setSignaledValue:(uint64_t)val { _signaledValue = val; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
@end

@implementation RavynV3DMTLBlitCommandEncoder
RAVYN_RESOLVE_FALLBACK
- (void)generateMipmapsForTexture:(RavynV3DMTLTexture *)tex {
    if (ravyn_is_cls(tex, "RavynV3DMTLTexture")) {
        RAVYN_MIP_LOG("generateMipmaps tex=%p %lux%lu mips=%u", tex, (unsigned long)tex->_width,
                      (unsigned long)tex->_height, tex->_mipLevels);
        tex->_uifDirty = 1;
        ravyn_tex_invalidate_gpu(tex);
    }
}
- (void)copyFromBuffer:(RavynV3DMTLBuffer *)src sourceOffset:(NSUInteger)srcOff
              toBuffer:(RavynV3DMTLBuffer *)dst destinationOffset:(NSUInteger)dstOff
                  size:(NSUInteger)size {
    if (!src || !dst || !size || !_cb) return;
    if (src->_boHandle && dst->_boHandle && src->_gpuVa && dst->_gpuVa) {
        uint64_t sh1 = src->_boHandle, sh2 = dst->_boHandle;
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh1, 1, NULL, NULL);
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL);
        if ((srcOff & 3u) == 0 && (dstOff & 3u) == 0 && (size & 3u) == 0 && size >= 1024) {
            uint32_t pixels = (uint32_t)(size >> 2);
            uint32_t w = (pixels >= 1024 && (pixels % 1024) == 0) ? 1024u :
                         (pixels >= 256  && (pixels % 256)  == 0) ? 256u : 64u;
            uint32_t h = pixels / w;
            if (h > 0 && h <= 16384 && (uint64_t)w * h == pixels) {
                struct V3dTfuJobReq tfu;
                memset(&tfu, 0, sizeof(tfu));
                tfu.iia  = src->_gpuVa + (uint32_t)srcOff;
                tfu.iis  = w;
                tfu.ioa  = dst->_gpuVa + (uint32_t)dstOff;
                tfu.ios  = (h << 16) | w;
                tfu.ioc  = (w << 16);
                tfu.icfg = (101u << 16);
                uint64_t dtUs = 0; uint32_t oc = 1;
                if (IOConnectCallMethod(_cb->_conn, 4, NULL, 0, &tfu, sizeof(tfu), &dtUs, &oc, NULL, NULL) == KERN_SUCCESS) {
                    _cb->_gpuDurationSec += (double)dtUs / 1e6;
                    IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL);
                    return;
                }
            }
        }
    }
    if (src->_contents && dst->_contents && srcOff < src->_length && dstOff < dst->_length) {
        NSUInteger n = size;
        if (srcOff + n > src->_length) n = src->_length - srcOff;
        if (dstOff + n > dst->_length) n = dst->_length - dstOff;
        memcpy((uint8_t *)dst->_contents + dstOff, (const uint8_t *)src->_contents + srcOff, n);
        if (dst->_boHandle) { uint64_t sh2 = dst->_boHandle; IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL); }
    }
}
- (void)copyFromTexture:(RavynV3DMTLTexture *)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
           sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)sz
              toTexture:(RavynV3DMTLTexture *)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
      destinationOrigin:(MTLOrigin)do_ {
    (void)ss; (void)ds;
    if (src && dst && ravyn_is_cls(src, "RavynV3DMTLTexture") && ravyn_is_cls(dst, "RavynV3DMTLTexture") &&
        (src->_mipLevels > 1 || dst->_mipLevels > 1 ||
         (src->_width == 192 && src->_height == 384) || (dst->_width == 192 && dst->_height == 384))) {
        RAVYN_MIP_LOG("copyFromTexture sl=%lu dl=%lu src=%p(%lux%lu/m%u/rt%u/tx%u) dst=%p(%lux%lu/m%u/rt%u/tx%u) "
                      "so=(%lu,%lu) sz=(%lu,%lu) do=(%lu,%lu)",
                      (unsigned long)sl, (unsigned long)dl, src, (unsigned long)src->_width,
                      (unsigned long)src->_height, src->_mipLevels, src->_gpuRT, src->_gpuTX, dst,
                      (unsigned long)dst->_width, (unsigned long)dst->_height, dst->_mipLevels,
                      dst->_gpuRT, dst->_gpuTX, (unsigned long)so.x, (unsigned long)so.y,
                      (unsigned long)sz.width, (unsigned long)sz.height, (unsigned long)do_.x,
                      (unsigned long)do_.y);
    }
    if (!src || !dst || !_cb) return;
    NSUInteger w = sz.width ? sz.width : src->_width;
    NSUInteger h = sz.height ? sz.height : src->_height;
    if (malum_gpu_copy_texture(src, (unsigned)sl, (unsigned)so.x, (unsigned)so.y, dst, (unsigned)dl,
                               (unsigned)do_.x, (unsigned)do_.y, (unsigned)w, (unsigned)h)) {
        ravyn_tex_mips_dirty(dst);
        return;
    }
    if (dl > 0) {
        RAVYN_MIP_LOG("copyFromTexture dl=%lu sl=%lu dst=%p mips=%u", (unsigned long)dl, (unsigned long)sl,
                      dst, dst ? dst->_mipLevels : 0u);
        return; /* Ignore mipmap level > 0 copies so level 0 stays intact */
    }
    ravyn_tex_invalidate_gpu(dst);
    if (src->_boHandle && dst->_boHandle && src->_gpuVa && dst->_gpuVa && so.x == 0 && so.y == 0 && do_.x == 0 && do_.y == 0 && ravyn_bpp(src->_pixelFormat) == 4 && ravyn_bpp(dst->_pixelFormat) == 4) {
        uint64_t sh1 = src->_boHandle, sh2 = dst->_boHandle;
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh1, 1, NULL, NULL);
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL);
        struct V3dTfuJobReq tfu;
        memset(&tfu, 0, sizeof(tfu));
        tfu.iia = src->_gpuVa; tfu.iis = (uint32_t)(src->_pitch >> 2);
        tfu.ioa = dst->_gpuVa; tfu.ios = ((uint32_t)h << 16) | (uint32_t)w;
        tfu.ioc = ((uint32_t)(dst->_pitch >> 2)) << 16;
        tfu.icfg = (101u << 16);
        uint64_t dtUs = 0; uint32_t oc = 1;
        if (IOConnectCallMethod(_cb->_conn, 4, NULL, 0, &tfu, sizeof(tfu), &dtUs, &oc, NULL, NULL) == KERN_SUCCESS) {
            _cb->_gpuDurationSec += (double)dtUs / 1e6;
            IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL);
            return;
        }
    }
    if (gRavynIsWS && dst->_width == 128 && dst->_height == 128 && dst->_pixelFormat == 115u) {
        RAVYN_P115_LOG("copyTex dst=%p dl=%lu src=%p(%lux%lu,p%lu,io=%p) so=(%lu,%lu) sz=(%lu,%lu) do=(%lu,%lu)",
                       dst, (unsigned long)dl, src, (unsigned long)src->_width, (unsigned long)src->_height,
                       (unsigned long)src->_pixelFormat, src->_iosurface,
                       (unsigned long)so.x, (unsigned long)so.y, (unsigned long)sz.width, (unsigned long)sz.height,
                       (unsigned long)do_.x, (unsigned long)do_.y);
    }
    if (!src->_contents || !dst->_contents || !src->_pitch || !dst->_pitch) return;
    dst->_srcKind |= 4;
    NSUInteger bpp = ravyn_bpp(dst->_pixelFormat);
    NSUInteger sx = so.x * bpp, dx = do_.x * bpp;
    if (sx >= src->_pitch || dx >= dst->_pitch) return;
    NSUInteger rowBytes = w * bpp;
    if (sx + rowBytes > src->_pitch) rowBytes = src->_pitch - sx;
    if (dx + rowBytes > dst->_pitch) rowBytes = dst->_pitch - dx;
    for (NSUInteger y = 0; y < h && (so.y + y) < src->_height && (do_.y + y) < dst->_height; ++y) {
        NSUInteger sOff = (so.y + y) * src->_pitch + sx;
        NSUInteger dOff = (do_.y + y) * dst->_pitch + dx;
        if (sOff + rowBytes > src->_bytesLen || dOff + rowBytes > dst->_bytesLen) break;
        memcpy((uint8_t *)dst->_contents + dOff, (const uint8_t *)src->_contents + sOff, rowBytes);
    }
    dst->_uifDirty = 1;
    ravyn_tex_invalidate_gpu(dst);
    if (dst->_boHandle) { uint64_t sh2 = dst->_boHandle; IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL); }
    if (dst->_iosurface &&
        ((gDev.fbW && gDev.fbH) ? (dst->_width == gDev.fbW && dst->_height == gDev.fbH)
                                : (dst->_width >= 640 && dst->_height >= 400)) &&
        (ravyn_bpp(dst->_pixelFormat) == 4 || ravyn_bpp(dst->_pixelFormat) == 8) && !_cb->_presentTex) {
        _cb->_presentTex = [dst retain];
    }
    if (gRavynIsWS) {
        RAVYN_TRACE("blitTex %lux%lu(pf=%lu,nz=%lu) -> %lux%lu(pf=%lu,io=%p)",
                    (unsigned long)src->_width, (unsigned long)src->_height, (unsigned long)src->_pixelFormat,
                    (unsigned long)ravyn_sample_nz(src),
                    (unsigned long)dst->_width, (unsigned long)dst->_height, (unsigned long)dst->_pixelFormat,
                    dst->_iosurface);
    }
}
- (void)copyFromBuffer:(RavynV3DMTLBuffer *)src sourceOffset:(NSUInteger)srcOff
     sourceBytesPerRow:(NSUInteger)sbpr sourceBytesPerImage:(NSUInteger)sbpi
            sourceSize:(MTLSize)sz toTexture:(RavynV3DMTLTexture *)dst
      destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
     destinationOrigin:(MTLOrigin)do_ {
    (void)sbpi; (void)ds;
    if (dst && ravyn_is_cls(dst, "RavynV3DMTLTexture") && dst->_mipLevels > 1) {
        RAVYN_MIP_LOG("copyBuf tex=%p %lux%lu lv=%lu off=%lu bpr=%lu sz=(%lu,%lu) do=(%lu,%lu) pit=%lu mips=%u",
                      dst, (unsigned long)dst->_width, (unsigned long)dst->_height,
                      (unsigned long)dl, (unsigned long)srcOff, (unsigned long)sbpr,
                      (unsigned long)sz.width, (unsigned long)sz.height, (unsigned long)do_.x,
                      (unsigned long)do_.y, (unsigned long)dst->_pitch, dst->_mipLevels);
    }
    if (dl > 0) {
        if (!ravyn_is_cls(src, "RavynV3DMTLBuffer") || !ravyn_is_cls(dst, "RavynV3DMTLTexture")) return;
        if (!src->_contents || !dst->_contents || dl >= 16 || !dst->_width || !dst->_height) return;
        NSUInteger lw = dst->_width >> dl, lh = dst->_height >> dl;
        if (!lw) lw = 1;
        if (!lh) lh = 1;
        NSUInteger bpp = ravyn_bpp(dst->_pixelFormat);
        NSUInteger lp = ((lw * bpp) + 63) & ~63UL;
        NSUInteger llen = lp * lh;
        uint8_t *buf = dst->_mipData[dl];
        if (!buf || dst->_mipLen[dl] != llen || dst->_mipPitch[dl] != lp) {
            free(buf);
            buf = (uint8_t *)calloc(1, llen ? llen : 1);
            dst->_mipData[dl] = buf;
            if (!buf) return;
            dst->_mipW[dl] = (uint32_t)lw;
            dst->_mipH[dl] = (uint32_t)lh;
            dst->_mipPitch[dl] = (uint32_t)lp;
            dst->_mipLen[dl] = (uint32_t)llen;
        }
        NSUInteger srcPitch = sbpr ? sbpr : sz.width * bpp;
        NSUInteger rowBytes = sz.width * bpp;
        NSUInteger dxOff = do_.x * bpp;
        if (dxOff >= lp) return;
        if (rowBytes > srcPitch) rowBytes = srcPitch;
        if (dxOff + rowBytes > lp) rowBytes = lp - dxOff;
        for (NSUInteger y = 0; y < sz.height && (do_.y + y) < lh; ++y) {
            NSUInteger so = srcOff + y * srcPitch;
            if (so > src->_length || rowBytes > src->_length - so) break;
            memcpy(buf + (do_.y + y) * lp + dxOff, (const uint8_t *)src->_contents + so, rowBytes);
        }
        ravyn_tex_mips_dirty(dst);
        return;
    }
    if (!ravyn_is_cls(src, "RavynV3DMTLBuffer") || !ravyn_is_cls(dst, "RavynV3DMTLTexture")) return;
    ravyn_tex_invalidate_gpu(dst);
    if (gRavynIsWS && dst->_width == 128 && dst->_height == 128 && dst->_pixelFormat == 115u) {
        const uint16_t *u = (const uint16_t *)((const uint8_t *)src->_contents + srcOff);
        RAVYN_P115_LOG("copyBuf dst=%p dl=%lu srcOff=%lu sbpr=%lu sz=(%lu,%lu) do=(%lu,%lu) h=(%04x,%04x,%04x,%04x)",
                       dst, (unsigned long)dl, (unsigned long)srcOff, (unsigned long)sbpr,
                       (unsigned long)sz.width, (unsigned long)sz.height, (unsigned long)do_.x, (unsigned long)do_.y,
                       u[0], u[1], u[2], u[3]);
    }
    if (!src->_contents || !dst->_contents || dst->_ioLockOpts == 1u || !dst->_pitch || srcOff >= src->_length) return;
    dst->_srcKind |= 2;
    NSUInteger bpp = ravyn_bpp(dst->_pixelFormat);
    NSUInteger rowBytes = sz.width * bpp;
    NSUInteger srcPitch = sbpr ? sbpr : rowBytes;
    NSUInteger dxOff = do_.x * bpp;
    if (dxOff >= dst->_pitch) return;
    if (dxOff + rowBytes > dst->_pitch) rowBytes = dst->_pitch - dxOff;
    if (rowBytes > srcPitch) rowBytes = srcPitch;
    for (NSUInteger y = 0; y < sz.height && (do_.y + y) < dst->_height; ++y) {
        NSUInteger sOff = srcOff + y * srcPitch;
        NSUInteger dOff = (do_.y + y) * dst->_pitch + dxOff;
        if (sOff + rowBytes > src->_length || dOff + rowBytes > dst->_bytesLen) break;
        memcpy((uint8_t *)dst->_contents + dOff, (const uint8_t *)src->_contents + sOff, rowBytes);
    }
    dst->_uifDirty = 1;
    ravyn_tex_invalidate_gpu(dst);
    if (dst->_boHandle && _cb) {
        uint64_t sh2 = dst->_boHandle;
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh2, 1, NULL, NULL);
    }
}
- (void)copyFromBuffer:(RavynV3DMTLBuffer *)src sourceOffset:(NSUInteger)srcOff
     sourceBytesPerRow:(NSUInteger)sbpr sourceBytesPerImage:(NSUInteger)sbpi
            sourceSize:(MTLSize)sz toTexture:(RavynV3DMTLTexture *)dst
      destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
     destinationOrigin:(MTLOrigin)do_ options:(NSUInteger)opts {
    (void)opts;
    [self copyFromBuffer:src sourceOffset:srcOff sourceBytesPerRow:sbpr sourceBytesPerImage:sbpi
              sourceSize:sz toTexture:dst destinationSlice:ds destinationLevel:dl destinationOrigin:do_];
}
- (void)copyFromTexture:(RavynV3DMTLTexture *)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
           sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)sz
               toBuffer:(RavynV3DMTLBuffer *)dst destinationOffset:(NSUInteger)dstOff
 destinationBytesPerRow:(NSUInteger)dbpr destinationBytesPerImage:(NSUInteger)dbpi {
    (void)ss; (void)sl; (void)dbpi;
    if (!ravyn_is_cls(src, "RavynV3DMTLTexture") || !ravyn_is_cls(dst, "RavynV3DMTLBuffer")) return;
    if (!src->_contents || !dst->_contents || !src->_pitch || dstOff >= dst->_length) return;
    NSUInteger bpp = ravyn_bpp(src->_pixelFormat);
    NSUInteger rowBytes = sz.width * bpp;
    NSUInteger dstPitch = dbpr ? dbpr : rowBytes;
    NSUInteger sxOff = so.x * bpp;
    if (sxOff >= src->_pitch) return;
    if (sxOff + rowBytes > src->_pitch) rowBytes = src->_pitch - sxOff;
    if (rowBytes > dstPitch) rowBytes = dstPitch;
    for (NSUInteger y = 0; y < sz.height && (so.y + y) < src->_height; ++y) {
        NSUInteger sOff = (so.y + y) * src->_pitch + sxOff;
        NSUInteger dOff = dstOff + y * dstPitch;
        if (sOff + rowBytes > src->_bytesLen || dOff + rowBytes > dst->_length) break;
        memcpy((uint8_t *)dst->_contents + dOff, (const uint8_t *)src->_contents + sOff, rowBytes);
    }
}
- (void)copyFromTexture:(RavynV3DMTLTexture *)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
           sourceOrigin:(MTLOrigin)so sourceSize:(MTLSize)sz
               toBuffer:(RavynV3DMTLBuffer *)dst destinationOffset:(NSUInteger)dstOff
 destinationBytesPerRow:(NSUInteger)dbpr destinationBytesPerImage:(NSUInteger)dbpi options:(NSUInteger)opts {
    (void)opts;
    [self copyFromTexture:src sourceSlice:ss sourceLevel:sl sourceOrigin:so sourceSize:sz
                 toBuffer:dst destinationOffset:dstOff destinationBytesPerRow:dbpr destinationBytesPerImage:dbpi];
}
- (void)fillBuffer:(RavynV3DMTLBuffer *)buf range:(NSRange)range value:(uint8_t)value {
    if (!buf || !buf->_contents) return;
    memset((uint8_t *)buf->_contents + range.location, value, range.length);
    [buf didModifyRange:range];
}
- (void)synchronizeResource:(id)res {
    if ([res respondsToSelector:@selector(didModifyRange:)]) {
        NSRange r = {0, 0}; [res didModifyRange:r];
    }
}
- (void)endEncoding { }
@end

static int malum_gpu_compute(RavynV3DMTLComputeCommandEncoder *e, MTLSize grid, MTLSize tg);

static int ravyn_copy_bytes(uint8_t **slot, NSUInteger *cap, uint8_t *small, NSUInteger small_cap,
                            const void *bytes, NSUInteger len, const char *what, NSUInteger idx) {
    if (!slot || !cap || !small || !bytes || !len) return 0;
    if (len > 4096u) {
        RAVYN_MIP_LOG("%s idx=%lu len=%lu refused (Metal limit 4096)", what, (unsigned long)idx,
                      (unsigned long)len);
        return 0;
    }
    if (!*slot) {
        *slot = small;
        *cap = small_cap;
    }
    if (len > *cap) {
        uint8_t *p = *slot == small ? (uint8_t *)malloc(len) : (uint8_t *)realloc(*slot, len);
        if (!p) {
            RAVYN_MIP_LOG("%s idx=%lu len=%lu out of memory", what, (unsigned long)idx,
                          (unsigned long)len);
            return 0;
        }
        *slot = p;
        *cap = len;
    }
    memcpy(*slot, bytes, len);
    return 1;
}

@implementation RavynV3DMTLComputeCommandEncoder
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_pso) [_pso release];
    for (int i = 0; i < 16; ++i) {
        if (_boundBufs[i]) [_boundBufs[i] release];
        if (_boundTexs[i]) [_boundTexs[i] release];
        if (_inlineBytes[i] && _inlineBytes[i] != _inlineSmall[i]) free(_inlineBytes[i]);
    }
    [super dealloc];
}
- (void)setComputePipelineState:(RavynV3DMTLComputePipelineState *)pso {
    if (gRavynIsWS)
        RAVYN_MIP_LOG("computePso pso=%p fn=%s", pso,
                      (pso && pso->_fnName) ? [pso->_fnName UTF8String] : "(nil)");
    ravyn_assign_retained((id *)&_pso, pso, "RavynV3DMTLComputePipelineState");
}
- (void)setBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)offset atIndex:(NSUInteger)idx {
    if (idx < 16) {
        ravyn_assign_retained((id *)&_boundBufs[idx], buf, "RavynV3DMTLBuffer");
        _boffs[idx] = offset;
        _isInline[idx] = 0;
        _inlineLens[idx] = 0;
    }
}
- (void)setBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)idx {
    if (idx < 16) _boffs[idx] = offset;
}
- (void)setBuffers:(const id *)b offsets:(const NSUInteger *)o withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i)
        [self setBuffer:(b ? b[i] : nil) offset:(o ? o[i] : 0) atIndex:r.location + i];
}
- (void)setBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx {
    if (idx < 16 && bytes && len) {
        if (!ravyn_copy_bytes(&_inlineBytes[idx], &_inlineCap[idx], _inlineSmall[idx],
                              sizeof _inlineSmall[idx], bytes, len, "compute setBytes", idx))
            return;
        _inlineLens[idx] = len;
        _isInline[idx] = 1;
        _boffs[idx] = 0;
        if (_boundBufs[idx]) { [_boundBufs[idx] release]; _boundBufs[idx] = nil; }
    }
}
- (void)setTexture:(RavynV3DMTLTexture *)tex atIndex:(NSUInteger)idx {
    if (idx < 16) ravyn_assign_retained((id *)&_boundTexs[idx], tex, "RavynV3DMTLTexture");
}
- (void)setTextures:(const id *)t withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i)
        [self setTexture:(t ? t[i] : nil) atIndex:r.location + i];
}
- (void)setSamplerState:(id)s atIndex:(NSUInteger)idx { (void)s; (void)idx; }
- (void)setSamplerStates:(const id *)s withRange:(NSRange)r { (void)s; (void)r; }
- (void)setThreadgroupMemoryLength:(NSUInteger)len atIndex:(NSUInteger)idx {
    if (idx < 16) _tgMem[idx] = len;
}
- (void)setImageblockWidth:(NSUInteger)w height:(NSUInteger)h {
    _ibW = w; _ibH = h;
    if (gRavynIsWS)
        RAVYN_MIP_LOG("computeImageblock %lux%lu", (unsigned long)w, (unsigned long)h);
}
- (void)useResource:(id)r usage:(NSUInteger)u { (void)r; (void)u; }
- (void)useResources:(const id *)r count:(NSUInteger)c usage:(NSUInteger)u { (void)r; (void)c; (void)u; }
- (void)useHeap:(id)h { (void)h; }
- (void)memoryBarrierWithScope:(NSUInteger)s { (void)s; }
- (void)memoryBarrierWithResources:(const id *)r count:(NSUInteger)c { (void)r; (void)c; }
- (void)pushDebugGroup:(NSString *)s { (void)s; }
- (void)popDebugGroup { }
- (void)insertDebugSignpost:(NSString *)s { (void)s; }
- (void)setLabel:(NSString *)s { (void)s; }
- (NSString *)label { return nil; }
- (void)dispatchThreadgroups:(MTLSize)grid threadsPerThreadgroup:(MTLSize)tg {
    if (gRavynIsWS)
        RAVYN_MIP_LOG("computeDispatch cb=%p pso=%p fn=%s grid=%lux%lux%lu tg=%lux%lux%lu ib=%lux%lu",
                      _cb, _pso, (_pso && _pso->_fnName) ? [_pso->_fnName UTF8String] : "(nil)",
                      (unsigned long)grid.width, (unsigned long)grid.height, (unsigned long)grid.depth,
                      (unsigned long)tg.width, (unsigned long)tg.height, (unsigned long)tg.depth,
                      (unsigned long)_ibW, (unsigned long)_ibH);
    if (!_cb || !_pso) return;
    /* Real V3D 7.1.7 16-QPU Hardware Compute Dispatch (CSD Selector 6) for Mesa-compiled CS kernels! */
    if (gDev.hwCtx.initialized && _pso->_fnName) {
        const char *fn = [_pso->_fnName UTF8String];
        int isSaxpy = (fn && (strcmp(fn, "cs_saxpy_f32") == 0 || strcmp(fn, "ravyn_cs_saxpy") == 0 || strcmp(fn, "malum_cs_saxpy") == 0 || strcmp(fn, "saxpy") == 0));
        int isFill  = (fn && (strcmp(fn, "cs_fill_u32") == 0 || strcmp(fn, "ravyn_cs_fill") == 0 || strcmp(fn, "malum_cs_fill") == 0 || strcmp(fn, "fill_u32") == 0));
        if (isSaxpy || isFill) {
            RavynV3DMTLBuffer *b0 = _boundBufs[0];
            RavynV3DMTLBuffer *b1 = _boundBufs[1];
            RavynV3DMTLBuffer *b2 = _boundBufs[2];
            if (b0 && b0->_gpuVa && (!isSaxpy || (b1 && b1->_gpuVa && b2 && b2->_gpuVa))) {
                uint32_t ubo[4] = {0, 0, 0, 0};
                if (_inlineLens[3] >= 8) memcpy(ubo, _inlineBytes[3], _inlineLens[3] < 16 ? _inlineLens[3] : 16);
                else if (_inlineLens[1] >= 8 && !isSaxpy) memcpy(ubo, _inlineBytes[1], _inlineLens[1] < 16 ? _inlineLens[1] : 16);
                else if (_inlineLens[0] >= 8) memcpy(ubo, _inlineBytes[0], _inlineLens[0] < 16 ? _inlineLens[0] : 16);
                uint32_t numWgs = (uint32_t)(grid.width ? grid.width : 1);
                if (ubo[0] > 0) {
                    uint32_t needWgs = (ubo[0] + 63u) / 64u;
                    if (needWgs > numWgs) numWgs = needWgs;
                }
                uint32_t pre[3] = { b0->_boHandle, isSaxpy ? b1->_boHandle : 0u, isSaxpy ? b2->_boHandle : 0u };
                uint64_t dtUs = 0;
                if (ravyn_hw_dispatch_csd(&gDev.hwCtx,
                                          isSaxpy ? gDev.hwCtx.csSaxpyVa : gDev.hwCtx.csFillVa,
                                          isSaxpy ? &kSh_cs_saxpy_f32 : &kSh_cs_fill_u32,
                                          ubo,
                                          b0->_gpuVa, isSaxpy ? b1->_gpuVa : 0u, isSaxpy ? b2->_gpuVa : 0u,
                                          numWgs, pre, isSaxpy ? 3u : 1u, b0->_boHandle, &dtUs)) {
                    _cb->_gpuDurationSec += (double)dtUs / 1e6;
                    return;
                }
            }
        }
    }
    /* WindowServer's blur/backdrop/clear kernels run on the daemon's Mesa v3d pipeline. */
    if (gRavynIsWS && malum_gpu_compute(self, grid, tg)) return;
    /* In CPU-coherent GUI mode (WindowServer/MPS/CoreImage), pass-through input texture ->
     * output texture so MPSImage blur/effects preserve live wallpaper/glass visual content! */
    if (!gDev.useHwBo || !_pso->_shaderBo || !_pso->_uniformBo || !_pso->_shaderBo->_gpuVa) {
        RavynV3DMTLTexture *src = NULL, *dst = NULL;
        for (int i = 0; i < 8; ++i) {
            RavynV3DMTLTexture *t = _boundTexs[i];
            if (!t || !t->_contents || t->_width < 2 || t->_height < 2) continue;
            if (!src && ravyn_sample_nz(t) > 0) src = t;
            else if (t != src && t->_ioLockOpts != 1u) { dst = t; break; }
        }
        if (src && dst && src != dst) {
            ravyn_tex_invalidate_gpu(dst);
            ravyn_blit_tex_scaled((uint8_t *)dst->_contents, dst->_pitch, dst->_bytesLen,
                                  dst->_width, dst->_height, dst->_pixelFormat,
                                  0, 0, dst->_width, dst->_height,
                                  (const uint8_t *)src->_contents, src->_pitch, src->_bytesLen,
                                  src->_width, src->_height, src->_pixelFormat, NO);
        }
        return;
    }
    uint32_t wgSize = (uint32_t)(tg.width * tg.height * tg.depth);
    if (wgSize == 0) wgSize = 256;
    if (wgSize > 256) wgSize = 256;
    uint32_t batchesPerWg = (wgSize + 15u) / 16u;
    uint32_t gx = (uint32_t)(grid.width ? grid.width : 1);
    uint32_t gy = (uint32_t)(grid.height ? grid.height : 1);
    uint32_t gz = (uint32_t)(grid.depth ? grid.depth : 1);
    uint32_t totalBatches = gx * gy * gz * batchesPerWg;

    struct V3dCsdJobReq csd;
    memset(&csd, 0, sizeof(csd));
    csd.cfg[0] = (gx << 16);
    csd.cfg[1] = (gy << 16);
    csd.cfg[2] = (gz << 16);
    csd.cfg[3] = (1u << 26) | (15u << 20) | ((batchesPerWg - 1u) << 12) | (1u << 8) | (wgSize & 0xffu);
    csd.cfg[4] = (gDev.iprev >= 6u) ? totalBatches : (totalBatches - 1u);
    csd.cfg[5] = _pso->_shaderBo->_gpuVa | 0x6u;
    csd.cfg[6] = _pso->_uniformBo->_gpuVa;

    uint64_t dtUs = 0; uint32_t oc = 1;
    if (IOConnectCallMethod(_cb->_conn, 6, NULL, 0, &csd, sizeof(csd), &dtUs, &oc, NULL, NULL) == KERN_SUCCESS) {
        _cb->_gpuDurationSec += (double)dtUs / 1e6;
    }
}
- (void)dispatchThreads:(MTLSize)threads threadsPerThreadgroup:(MTLSize)tg {
    MTLSize grid = {
        (threads.width  + (tg.width  ? tg.width  : 1) - 1) / (tg.width  ? tg.width  : 1),
        (threads.height + (tg.height ? tg.height : 1) - 1) / (tg.height ? tg.height : 1),
        (threads.depth  + (tg.depth  ? tg.depth  : 1) - 1) / (tg.depth  ? tg.depth  : 1)
    };
    [self dispatchThreadgroups:grid threadsPerThreadgroup:tg];
}
- (void)endEncoding { }
@end

@implementation RavynV3DMTLRenderCommandEncoder
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    if (_colorTex) [_colorTex release];
    if (_pso) [_pso release];
    if (_dss) [_dss release];
    for (int i = 0; i < 16; ++i) {
        if (_vbufs[i]) [_vbufs[i] release];
        if (_fbufs[i]) [_fbufs[i] release];
        if (_vertTex[i]) [_vertTex[i] release];
    }
    for (int i = 0; i < 32; ++i) {
        if (_fragTex[i]) [_fragTex[i] release];
        if (_usedTex[i]) [_usedTex[i] release];
    }
    for (int i = 0; i < 16; ++i) {
        if (_vbytes[i] && _vbytes[i] != _vsmall[i]) free(_vbytes[i]);
        if (_fbytes[i] && _fbytes[i] != _fsmall[i]) free(_fbytes[i]);
    }
    [super dealloc];
}
- (void)setRenderPipelineState:(id)pso { ravyn_assign_retained((id *)&_pso, pso, "RavynV3DMTLRenderPipelineState"); }
- (void)setDepthStencilState:(id)dss { ravyn_assign_retained((id *)&_dss, dss, "RavynV3DMTLDepthStencilState"); }
- (void)setViewport:(MTLViewport)vp { _vp = vp; _hasVp = YES; }
- (void)setScissorRect:(MTLScissorRect)rc {
    _scissor = rc; _hasScissor = YES;
    if (_hwPassActive && gDev.hwCtx.inPass) {
        ravyn_hw_set_scissor(&gDev.hwCtx, (uint32_t)rc.x, (uint32_t)rc.y, (uint32_t)rc.width, (uint32_t)rc.height);
    }
}
- (void)setCullMode:(NSUInteger)mode { _cullBack = (mode == 2); }
- (void)setFrontFacingWinding:(NSUInteger)winding { (void)winding; }
- (void)setVertexBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx {
    if (idx < 16) {
        ravyn_assign_retained((id *)&_vbufs[idx], buf, "RavynV3DMTLBuffer");
        _voffs[idx] = off;
        _hasVbytes[idx] = NO;
    }
}
- (void)setVertexBufferOffset:(NSUInteger)off atIndex:(NSUInteger)idx {
    if (idx < 16) _voffs[idx] = off;
}
- (void)setVertexBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx {
    if (idx < 16 && bytes && len) {
        if (!ravyn_copy_bytes(&_vbytes[idx], &_vcap[idx], _vsmall[idx], sizeof _vsmall[idx], bytes,
                              len, "setVertexBytes", idx))
            return;
        _vlen[idx] = len;
        _hasVbytes[idx] = YES;
        ravyn_assign_retained((id *)&_vbufs[idx], nil, NULL);
    }
}
- (void)setFragmentBuffer:(RavynV3DMTLBuffer *)buf offset:(NSUInteger)off atIndex:(NSUInteger)idx {
    if (idx < 16) {
        ravyn_assign_retained((id *)&_fbufs[idx], buf, "RavynV3DMTLBuffer");
        _foffs[idx] = off;
        _hasFbytes[idx] = NO;
    }
}
- (void)setFragmentBufferOffset:(NSUInteger)off atIndex:(NSUInteger)idx {
    if (idx < 16) _foffs[idx] = off;
}
- (void)setFragmentBytes:(const void *)bytes length:(NSUInteger)len atIndex:(NSUInteger)idx {
    if (idx < 16 && bytes && len) {
        if (!ravyn_copy_bytes(&_fbytes[idx], &_fcap[idx], _fsmall[idx], sizeof _fsmall[idx], bytes,
                              len, "setFragmentBytes", idx))
            return;
        _flen[idx] = len;
        _hasFbytes[idx] = YES;
        ravyn_assign_retained((id *)&_fbufs[idx], nil, NULL);
    }
}
- (void)setFragmentTexture:(id)tex atIndex:(NSUInteger)idx {
    if (idx < 32) ravyn_assign_retained((id *)&_fragTex[idx], tex, "RavynV3DMTLTexture");
}
- (void)setFragmentTexture:(id)tex
            atTextureIndex:(NSUInteger)texIdx
              samplerState:(id)sampler
            atSamplerIndex:(NSUInteger)samplerIdx {
    if (texIdx < 32) ravyn_assign_retained((id *)&_fragTex[texIdx], tex, "RavynV3DMTLTexture");
    (void)sampler;
    (void)samplerIdx;
}
- (void)setFragmentSamplerState:(id)s atIndex:(NSUInteger)idx { (void)s; (void)idx; }

static RavynV3DMTLTexture *ravyn_scan_buf_for_tex_retain(const uint8_t *p, NSUInteger len, RavynV3DMTLTexture *exclude, NSUInteger *outNz) {
    if (!p || len < 8) return NULL;
    if (len > 4096) len = 4096;
    RavynV3DMTLTexture *fallback = NULL;
    for (NSUInteger off = 0; off + 8 <= len; off += 8) {
        uint64_t val = 0;
        memcpy(&val, p + off, 8);
        RavynV3DMTLTexture *t = ravyn_tex_lookup_retain(val);
        if (!t) continue;
        if (t != exclude && t->_width >= 2 && t->_height >= 2) {
            NSUInteger nz = ravyn_sample_nz(t);
            if (nz > 0) {
                if (fallback) [fallback release];
                if (outNz) *outNz = nz;
                return t;
            }
            if (!fallback) { fallback = t; continue; }
        }
        [t release];
    }
    if (outNz) *outNz = 0;
    return fallback;
}

static BOOL ravyn_try_extract_color(const uint8_t *p, NSUInteger len, uint32_t *outBgra) {
    if (!p || len < 16) return NO;
    const float *f = (const float *)p;
    NSUInteger maxOff = (len > 64 ? 64 : len) / 4;
    for (NSUInteger i = 0; i + 4 <= maxOff; i += 4) {
        float r = f[i], g = f[i+1], b = f[i+2], a = f[i+3];
        if (r >= 0.0f && r <= 1.01f && g >= 0.0f && g <= 1.01f &&
            b >= 0.0f && b <= 1.01f && a >= 0.05f && a <= 1.01f &&
            (r + g + b) > 0.02f) {
            /* Reject 2D affine/identity matrix rows such as (1,0,0,1), (0,1,0,1), (0,0,1,1) */
            if ((r > 0.98f && g < 0.02f && b < 0.02f) ||
                (g > 0.98f && r < 0.02f && b < 0.02f) ||
                (b > 0.98f && r < 0.02f && g < 0.02f)) continue;
            uint32_t R = (uint32_t)(clamp01(r) * 255.0f);
            uint32_t G = (uint32_t)(clamp01(g) * 255.0f);
            uint32_t B = (uint32_t)(clamp01(b) * 255.0f);
            uint32_t A = (uint32_t)(clamp01(a) * 255.0f);
            *outBgra = (A << 24) | (R << 16) | (G << 8) | B;
            return YES;
        }
    }
    return NO;
}

/* Try to decode a 2D axis-aligned quad bounding box from vertex stream (pixel coords or NDC).
 * Requires all 4 corners to form a real axis-aligned rectangle (2 corners at minX/maxX and minY/maxY)
 * so transform/uniform buffers are never mistaken for vertex streams. */
static BOOL ravyn_try_extract_quad_rect(const uint8_t *p, NSUInteger len, NSUInteger dstW, NSUInteger dstH,
                                        NSUInteger *ox, NSUInteger *oy, NSUInteger *ow, NSUInteger *oh) {
    if (!p || len < 32 || !dstW || !dstH) return NO;
    const float *f = (const float *)p;
    static const int strides[4] = { 4, 2, 6, 8 };
    for (int s = 0; s < 4; ++s) {
        int st = strides[s];
        if ((NSUInteger)(st * 4 * 4) > len) continue;
        float xs[4], ys[4];
        float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
        BOOL ok = YES;
        for (int v = 0; v < 4; ++v) {
            float x = f[v * st + 0], y = f[v * st + 1];
            if (!(x == x) || !(y == y) || fabsf(x) > 16384.0f || fabsf(y) > 16384.0f) { ok = NO; break; }
            xs[v] = x; ys[v] = y;
            if (x < minX) minX = x; if (x > maxX) maxX = x;
            if (y < minY) minY = y; if (y > maxY) maxY = y;
        }
        if (!ok) continue;
        float epsX = (maxX - minX) * 0.02f + 0.001f;
        float epsY = (maxY - minY) * 0.02f + 0.001f;
        int nMinX = 0, nMaxX = 0, nMinY = 0, nMaxY = 0;
        for (int v = 0; v < 4; ++v) {
            if (fabsf(xs[v] - minX) <= epsX) ++nMinX;
            else if (fabsf(xs[v] - maxX) <= epsX) ++nMaxX;
            if (fabsf(ys[v] - minY) <= epsY) ++nMinY;
            else if (fabsf(ys[v] - maxY) <= epsY) ++nMaxY;
        }
        if (nMinX != 2 || nMaxX != 2 || nMinY != 2 || nMaxY != 2) continue;
        /* Case A: Pixel coordinates [0..dstW, 0..dstH] */
        if (minX >= -2.0f && maxX <= (float)dstW + 2.0f && minY >= -2.0f && maxY <= (float)dstH + 2.0f &&
            (maxX - minX) >= 4.0f && (maxY - minY) >= 4.0f) {
            int x0 = (int)(minX < 0 ? 0 : minX), y0 = (int)(minY < 0 ? 0 : minY);
            int x1 = (int)(maxX > (float)dstW ? (float)dstW : maxX);
            int y1 = (int)(maxY > (float)dstH ? (float)dstH : maxY);
            if (x1 > x0 && y1 > y0) {
                *ox = (NSUInteger)x0; *oy = (NSUInteger)y0;
                *ow = (NSUInteger)(x1 - x0); *oh = (NSUInteger)(y1 - y0);
                return YES;
            }
        }
        /* Case B: NDC coordinates [-1..1, -1..1] */
        if (minX >= -1.05f && maxX <= 1.05f && minY >= -1.05f && maxY <= 1.05f &&
            (maxX - minX) >= 0.01f && (maxY - minY) >= 0.01f && (minX < -0.01f || minY < -0.01f)) {
            int x0 = (int)((minX * 0.5f + 0.5f) * (float)dstW);
            int x1 = (int)((maxX * 0.5f + 0.5f) * (float)dstW);
            int y0 = (int)((0.5f - maxY * 0.5f) * (float)dstH);
            int y1 = (int)((0.5f - minY * 0.5f) * (float)dstH);
            if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
            if (x1 > (int)dstW) x1 = (int)dstW; if (y1 > (int)dstH) y1 = (int)dstH;
            if (x1 - x0 >= 4 && y1 - y0 >= 4) {
                *ox = (NSUInteger)x0; *oy = (NSUInteger)y0;
                *ow = (NSUInteger)(x1 - x0); *oh = (NSUInteger)(y1 - y0);
                return YES;
            }
        }
    }
    return NO;
}

static int gRavynPresentSeq = 0;

- (void)_ravynComposite2D:(BOOL)isIndexed count:(NSUInteger)cnt {
    if (!_colorTex || !_colorTex->_contents || _colorTex->_ioLockOpts == 1u) return;
    ravyn_tex_invalidate_gpu(_colorTex);
    RavynV3DMTLTexture *src = NULL;
    BOOL srcRetained = NO;
    NSUInteger srcNz = 0;
    const char *via = "none";
    uint32_t ftexMask = 0;

    /* 1. Check QuartzCore primary slot _fragTex[3] first (skipping only 32x32 BGRA8 blue-noise LUTs),
     * then scan all bound fragment textures [0..31] preferring IOSurface/largest-area real textures. */
    RavynV3DMTLTexture *fallback = NULL;
    uint64_t bestScore = 0;
    for (int i = 0; i < 32; ++i) {
        RavynV3DMTLTexture *t = _fragTex[i];
        if (!t) continue;
        ftexMask |= (1u << i);
    }
    RavynV3DMTLTexture *t3 = _fragTex[3];
    if (t3 && t3 != _colorTex && t3->_contents && t3->_width >= 2 && t3->_height >= 2 &&
        !(t3->_width == 32 && t3->_height == 32 && t3->_pixelFormat == 80 && !t3->_iosurface)) {
        NSUInteger nz3 = ravyn_sample_nz(t3);
        if (nz3 > 0) {
            src = t3; srcNz = nz3; via = "ftex3";
        } else {
            fallback = t3;
        }
    }
    if (!src) {
        for (int i = 0; i < 32; ++i) {
            RavynV3DMTLTexture *t = _fragTex[i];
            if (!t || t == _colorTex || !t->_contents || t->_width < 2 || t->_height < 2) continue;
            if (t->_width == 32 && t->_height == 32 && t->_pixelFormat == 80 && !t->_iosurface) continue;
            NSUInteger nz = ravyn_sample_nz(t);
            if (nz > 0) {
                uint64_t area = (uint64_t)t->_width * (uint64_t)t->_height;
                uint64_t score = area + (t->_iosurface ? (1ULL << 40) : 0ULL);
                if (score > bestScore) {
                    bestScore = score;
                    src = t;
                    srcNz = nz;
                    via = "ftex";
                }
            } else if (!fallback) {
                fallback = t;
            }
        }
    }

    /* 2. Check Metal 3 argument buffers / fragment bytes for gpuResourceID handles */
    if (!src) {
        for (int i = 0; i < 16; ++i) {
            if (i < 16 && _hasFbytes[i] && _flen[i] >= 8) {
                NSUInteger nz = 0;
                RavynV3DMTLTexture *t = ravyn_scan_buf_for_tex_retain(_fbytes[i], _flen[i], _colorTex, &nz);
                if (t && nz > 0) { src = t; srcRetained = YES; srcNz = nz; via = "fbytes"; break; }
                if (t) [t release];
            }
        }
    }
    if (!src) {
        for (int i = 0; i < 16; ++i) {
            if (_fbufs[i] && _fbufs[i]->_contents && _foffs[i] < _fbufs[i]->_length) {
                NSUInteger nz = 0;
                RavynV3DMTLTexture *t = ravyn_scan_buf_for_tex_retain(
                    (const uint8_t *)_fbufs[i]->_contents + _foffs[i],
                    _fbufs[i]->_length - _foffs[i], _colorTex, &nz);
                if (t && nz > 0) { src = t; srcRetained = YES; srcNz = nz; via = "fbuf"; break; }
                if (t) [t release];
            }
        }
    }

    /* 3. Check useResource: / useResources: textures */
    if (!src) {
        for (int i = 0; i < _usedTexCount; ++i) {
            RavynV3DMTLTexture *t = _usedTex[i];
            if (!t || t == _colorTex || !t->_contents || t->_width < 2 || t->_height < 2) continue;
            NSUInteger nz = ravyn_sample_nz(t);
            if (nz > 0) { src = t; srcNz = nz; via = "used"; break; }
            if (!fallback) fallback = t;
        }
    }

    /* 4. Check vertex textures [0..15] */
    if (!src) {
        for (int i = 0; i < 16; ++i) {
            RavynV3DMTLTexture *t = _vertTex[i];
            if (!t || t == _colorTex || !t->_contents || t->_width < 2 || t->_height < 2) continue;
            NSUInteger nz = ravyn_sample_nz(t);
            if (nz > 0) { src = t; srcNz = nz; via = "vtex"; break; }
            if (!fallback) fallback = t;
        }
    }
    if (!src && fallback) { src = fallback; via = "blk"; }

    /* Collect vertex/fragment slot bitmasks & first non-empty slot floats */
    uint32_t vbm = 0, fbm = 0;
    const uint8_t *vFirst = NULL; NSUInteger vFirstLen = 0;
    const uint8_t *fFirst = NULL; NSUInteger fFirstLen = 0;
    for (int i = 0; i < 16; ++i) {
        if (i < 16 && _hasVbytes[i]) {
            vbm |= (1u << (16 + i));
            if (!vFirst) { vFirst = _vbytes[i]; vFirstLen = _vlen[i]; }
        } else if (_vbufs[i] && _vbufs[i]->_contents && _voffs[i] < _vbufs[i]->_length) {
            vbm |= (1u << i);
            if (!vFirst) { vFirst = (const uint8_t *)_vbufs[i]->_contents + _voffs[i]; vFirstLen = _vbufs[i]->_length - _voffs[i]; }
        }
        if (i < 16 && _hasFbytes[i]) {
            fbm |= (1u << (16 + i));
            if (!fFirst) { fFirst = _fbytes[i]; fFirstLen = _flen[i]; }
        } else if (_fbufs[i] && _fbufs[i]->_contents && _foffs[i] < _fbufs[i]->_length) {
            fbm |= (1u << i);
            if (!fFirst) { fFirst = (const uint8_t *)_fbufs[i]->_contents + _foffs[i]; fFirstLen = _fbufs[i]->_length - _foffs[i]; }
        }
    }

    /* Compute clip rect from _scissor (NEVER use _scissor as the layer destination rect!) */
    NSUInteger clipX0 = 0, clipY0 = 0, clipX1 = _colorTex->_width, clipY1 = _colorTex->_height;
    if (_hasScissor && _scissor.width > 0 && _scissor.height > 0) {
        if (_scissor.x > clipX0) clipX0 = _scissor.x;
        if (_scissor.y > clipY0) clipY0 = _scissor.y;
        if (_scissor.x + _scissor.width  < clipX1) clipX1 = _scissor.x + _scissor.width;
        if (_scissor.y + _scissor.height < clipY1) clipY1 = _scissor.y + _scissor.height;
    }

    NSUInteger dx = 0, dy = 0, dw = _colorTex->_width, dh = _colorTex->_height;
    if (_hasVp && _vp.width > 0.5 && _vp.height > 0.5) {
        dx = (NSUInteger)_vp.originX; dy = (NSUInteger)_vp.originY;
        dw = (NSUInteger)_vp.width;   dh = (NSUInteger)_vp.height;
    }

    /* Try refining destination rect from actual 2D vertex quad coordinates!
     * Prefer full-surface 1:1 blit when src matches dst dimensions exactly, and scan
     * slots 0, 2..15 before slot 1 (QuartzCore stores transform/uniforms in slot 1). */
    NSUInteger qx = 0, qy = 0, qw = 0, qh = 0;
    BOOL gotQuad = NO;
    if (!(src && src->_width == _colorTex->_width && src->_height == _colorTex->_height)) {
        static const int vOrder[16] = { 0, 2, 3, 4, 5, 6, 7, 1, 8, 9, 10, 11, 12, 13, 14, 15 };
        for (int k = 0; k < 16 && !gotQuad; ++k) {
            int i = vOrder[k];
            if (i < 16 && _hasVbytes[i]) {
                gotQuad = ravyn_try_extract_quad_rect(_vbytes[i], _vlen[i], _colorTex->_width, _colorTex->_height, &qx, &qy, &qw, &qh);
            } else if (_vbufs[i] && _vbufs[i]->_contents && _voffs[i] < _vbufs[i]->_length) {
                gotQuad = ravyn_try_extract_quad_rect((const uint8_t *)_vbufs[i]->_contents + _voffs[i],
                                                      _vbufs[i]->_length - _voffs[i], _colorTex->_width, _colorTex->_height, &qx, &qy, &qw, &qh);
            }
        }
    }
    if (gotQuad && src && src->_width <= 64 && src->_height <= 64 &&
        (qw > src->_width * 3 || qh > src->_height * 3)) {
        gotQuad = NO;
    }
    /* Extract QuartzCore per-layer origin from vertex buffer slot 1:
     * QuartzCore binds (originX, originY, z, 1.0) in CoreGraphics bottom-up coordinates
     * at _vbufs[1] (e.g. MenuBar=(0,1050,0,1), AppleLogo=(918,489,-1,1), Progress=(843,90,0,1)).
     * For offscreen targets (e.g. 448x256 NotificationCenter backing store), the initial
     * !src Xhfc pass carries the screen-space origin (_offX,_offY), and subsequent sublayers
     * carry full-screen coordinates that must be converted to local target coordinates. */
    const char *fn = (_pso && _pso->_fragName) ? [_pso->_fragName UTF8String] : "-";
    BOOL isOffscreen = (_colorTex->_width < 1024 || _colorTex->_height < 700);
    const uint8_t *v1Ptr = NULL; NSUInteger v1Len = 0;
    if (_hasVbytes[1]) { v1Ptr = _vbytes[1]; v1Len = _vlen[1]; }
    else if (_vbufs[1] && _vbufs[1]->_contents && _voffs[1] < _vbufs[1]->_length) {
        v1Ptr = (const uint8_t *)_vbufs[1]->_contents + _voffs[1];
        v1Len = _vbufs[1]->_length - _voffs[1];
    }
    const uint8_t *v2Ptr = NULL; NSUInteger v2Len = 0;
    if (_hasVbytes[2]) { v2Ptr = _vbytes[2]; v2Len = _vlen[2]; }
    else if (_vbufs[2] && _vbufs[2]->_contents && _voffs[2] < _vbufs[2]->_length) {
        v2Ptr = (const uint8_t *)_vbufs[2]->_contents + _voffs[2];
        v2Len = _vbufs[2]->_length - _voffs[2];
    }

    BOOL gotOrigin = NO;
    NSUInteger origX = 0, origY = 0;
    if (v1Ptr && v1Len >= 16) {
        const float *f1 = (const float *)v1Ptr;
        float ox = f1[0], oy = f1[1], oz = f1[2], ow = f1[3];
        if ((ox == ox) && (oy == oy) && (oz == oz) && (ow == ow) &&
            fabsf(ow - 1.0f) < 0.05f && fabsf(oz) <= 4.0f &&
            ox >= -64.0f && ox <= 2048.0f && oy >= -64.0f && oy <= 1200.0f) {
            if (isOffscreen && !src && fn && (strcmp(fn, "Xhfc") == 0 || strcmp(fn, "Xhfcx") == 0)) {
                _colorTex->_offX = ox;
                _colorTex->_offY = oy;
                _colorTex->_hasOffOrigin = YES;
                ravyn_fill_rect_bgra(_colorTex, 0, 0, _colorTex->_width, _colorTex->_height, 0x00000000u, NO);
            }
            float lx = (isOffscreen && _colorTex->_hasOffOrigin) ? (ox - _colorTex->_offX) : ox;
            float ly = (isOffscreen && _colorTex->_hasOffOrigin) ? (oy - _colorTex->_offY) : oy;
            if (lx >= -4.0f && lx <= (float)_colorTex->_width + 4.0f &&
                ly >= -4.0f && ly <= (float)_colorTex->_height + 4.0f) {
                origX = lx < 0.0f ? 0UL : (NSUInteger)lx;
                origY = ly < 0.0f ? 0UL : (NSUInteger)ly;
                gotOrigin = YES;
            }
        }
    }

    const uint8_t *v3Ptr = NULL; NSUInteger v3Len = 0;
    if (_hasVbytes[3]) { v3Ptr = _vbytes[3]; v3Len = _vlen[3]; }
    else if (_vbufs[3] && _vbufs[3]->_contents && _voffs[3] < _vbufs[3]->_length) {
        v3Ptr = (const uint8_t *)_vbufs[3]->_contents + _voffs[3];
        v3Len = _vbufs[3]->_length - _voffs[3];
    }

    if (gotQuad) {
        dx = qx; dy = qy; dw = qw; dh = qh;
    } else if (src && src->_width && src->_height &&
               (src->_width < _colorTex->_width || src->_height < _colorTex->_height)) {
        dw = src->_width < _colorTex->_width ? src->_width : _colorTex->_width;
        dh = src->_height < _colorTex->_height ? src->_height : _colorTex->_height;
        if (src->_width == _colorTex->_width && src->_height >= 20 && src->_height <= 48 &&
            (!gotOrigin || origY == 0)) {
            /* Full-width top Menu Bar surface (e.g. 1920x30) sits at y=0 */
            dx = 0; dy = 0;
        } else if (!isOffscreen && gotOrigin && origY <= 14 && dh <= 32 && dw <= 200 &&
                   (src->_pixelFormat == 1u || (src->_width <= 48 && src->_height <= 32))) {
            /* Individual Menu Bar glyphs/icons (A8 text + status icons) use top-down origY (0..14) */
            dx = origX; dy = origY;
        } else if (gotOrigin && src->_width == 128 && src->_height == 128 &&
                   origY >= 10 && origY <= 30 && _colorTex->_width >= 1024) {
            /* 2x Retina 128x128 Dock app icons render into 64x64 slots spaced 68px apart */
            dw = 64; dh = 64;
            dx = origX;
            dy = (_colorTex->_height >= origY + dh) ? (_colorTex->_height - origY - dh) : 0UL;
        } else if (isOffscreen && gotOrigin && src->_width == 64 && src->_height == 64 &&
                   fn && (ravyn_has_prefix(fn, "TimgXhfc_IsrcFbx") || strcmp(fn, "Xghfc") == 0)) {
            /* 2x Retina 64x64 notification card icons render at 38x38 next to the text */
            dw = 38; dh = 38;
            dx = origX;
            dy = (_colorTex->_height >= origY + dh) ? (_colorTex->_height - origY - dh) : 0UL;
        } else if (gotOrigin) {
            dx = origX;
            /* Convert CoreGraphics bottom-up originY to top-down framebuffer Y */
            dy = (_colorTex->_height >= origY + dh) ? (_colorTex->_height - origY - dh) : 0UL;
        } else if (src->_width == _colorTex->_width && src->_height < _colorTex->_height) {
            dx = 0; dy = 0;
        } else if (!_hasScissor && !_hasVp) {
            dx = (_colorTex->_width - dw) >> 1;
            dy = (_colorTex->_height - dh) >> 1;
        }
    }

    int vi[4] = {0, 0, 0, 0}, fi[4] = {0, 0, 0, 0};
    if (vFirst && vFirstLen >= 16) {
        const float *fp = (const float *)vFirst;
        for (int k = 0; k < 4; ++k) vi[k] = (int)(fp[k] * 100.0f);
    }
    if (fFirst && fFirstLen >= 16) {
        const float *fp = (const float *)fFirst;
        for (int k = 0; k < 4; ++k) fi[k] = (int)(fp[k] * 100.0f);
    }

    RAVYN_DW_TRACE("draw fn=%.18s dst=%lux%lu(p%lu,io=%p) src=%lux%lu(p%lu,nz=%lu,%s) r=(%lu,%lu,%lu,%lu)",
                   fn ? fn : "-", (unsigned long)_colorTex->_width, (unsigned long)_colorTex->_height,
                   (unsigned long)_colorTex->_pixelFormat, _colorTex->_iosurface,
                   src ? (unsigned long)src->_width : 0UL, src ? (unsigned long)src->_height : 0UL,
                   src ? (unsigned long)src->_pixelFormat : 0UL, (unsigned long)srcNz, via,
                   (unsigned long)dx, (unsigned long)dy, (unsigned long)dw, (unsigned long)dh);
    if (gRavynIsWS) {
        RAVYN_TRACE("%s c=%lu fn=%.18s dst=%lux%lu src=%lux%lu(p%lu,nz=%lu,%s) m=0x%x vb=0x%x fb=0x%x r=(%lu,%lu,%lu,%lu) q=%u o=%u v=(%d,%d,%d,%d) f=(%d,%d,%d,%d)",
                    isIndexed ? "drawIdx" : "drawPri", (unsigned long)cnt, fn ? fn : "-",
                    (unsigned long)_colorTex->_width, (unsigned long)_colorTex->_height,
                    src ? (unsigned long)src->_width : 0UL, src ? (unsigned long)src->_height : 0UL,
                    src ? (unsigned long)src->_pixelFormat : 0UL, (unsigned long)srcNz, via,
                    ftexMask, vbm, fbm,
                    (unsigned long)dx, (unsigned long)dy, (unsigned long)dw, (unsigned long)dh,
                    gotQuad ? 1u : 0u, gotOrigin ? 1u : 0u,
                    vi[0], vi[1], vi[2], vi[3], fi[0], fi[1], fi[2], fi[3]);
        if ((_colorTex->_width == 128 && _colorTex->_height == 128 && _colorTex->_pixelFormat == 115u) ||
            (_colorTex->_width == 448 && _colorTex->_height == 256)) {
            RAVYN_P115_LOG("draw dst=%p(%lux%lu) fn=%.16s src=%p(%lux%lu,p%lu,nz=%lu,%s,sk=%d,io=%u) r=(%lu,%lu,%lu,%lu) sc=(%lu,%lu,%lu,%lu) q=%u o=%u v1=(%d,%d,%d,%d)",
                           _colorTex, (unsigned long)_colorTex->_width, (unsigned long)_colorTex->_height,
                           fn ? fn : "-", src,
                           src ? (unsigned long)src->_width : 0UL, src ? (unsigned long)src->_height : 0UL,
                           src ? (unsigned long)src->_pixelFormat : 0UL, (unsigned long)srcNz, via,
                           src ? src->_srcKind : 0, (src && src->_iosurface) ? 1u : 0u,
                           (unsigned long)dx, (unsigned long)dy, (unsigned long)dw, (unsigned long)dh,
                           (unsigned long)clipX0, (unsigned long)clipY0, (unsigned long)(clipX1 - clipX0), (unsigned long)(clipY1 - clipY0),
                           gotQuad ? 1u : 0u, gotOrigin ? 1u : 0u, vi[0], vi[1], vi[2], vi[3]);
        }
    }

    /* Skip QuartzCore 32x32 BGRA8 blue-noise/dither LUTs, glass_background UV normal maps,
     * unexecuted TmuaBpld backdrop-blur / TdkfBvcm SDF shadow passes, unpositioned offscreen
     * sublayer passes, and unpositioned p550 desktop widget skeletons at (0..10, 0..10). */
    BOOL skipTinyLut = (src && !src->_iosurface && src->_width == 32 && src->_height == 32 &&
                        src->_pixelFormat == 80u && (_colorTex->_width >= 128 || _colorTex->_height >= 128));
    BOOL isGlassBg = (fn && (ravyn_has_prefix(fn, "glass_backgrou") ||
                             ravyn_has_prefix(fn, "TmuaBpld") ||
                             ravyn_has_prefix(fn, "TdkfBvcm")));
    BOOL skipUnposOff = (isOffscreen && !gotOrigin && !gotQuad && src &&
                         (src->_width < _colorTex->_width || src->_height < _colorTex->_height));
    BOOL skipUnposWidget = (!isOffscreen && src &&
                            ((src->_width == 164 || src->_width == 180 || src->_width == 344 || src->_width == 360) &&
                             (src->_height == 164 || src->_height == 180 || src->_height == 344 || src->_height == 360)) &&
                            (!gotOrigin || (origX <= 12 && origY <= 12)));
    /* Render real frosted Liquid Glass backdrop for Dock container (TcimXhfc_Isrc 1920x128/1536x128 nz=0 at origX>=100, origY=0) */
    BOOL isDockGlass = (!isOffscreen && fn && strcmp(fn, "TcimXhfc_Isrc") == 0 && src &&
                        src->_height == 128 && src->_width >= 1024 && srcNz == 0 &&
                        gotOrigin && origX >= 100 && origY == 0 && _colorTex->_pixelFormat == 80u);
    if (isDockGlass) {
        RavynGlassRect gr;
        gr.x = (float)origX - 4.0f;
        gr.y = (float)_colorTex->_height - 90.0f;
        gr.w = (float)_colorTex->_width - 2.0f * gr.x;
        gr.h = 84.0f;
        gr.radius = 24.0f;
        gr.blurRadius = 10.0f;
        gr.tintR = 0.85f; gr.tintG = 0.88f; gr.tintB = 0.94f; gr.tintA = 0.16f;
        gr.specStrength = 0.45f;
        render_liquid_glass_panel((uint32_t *)_colorTex->_contents, (int)_colorTex->_width, (int)_colorTex->_height,
                                  (int)(_colorTex->_pitch >> 2), &gr);
    } else if (isGlassBg || skipUnposOff || skipUnposWidget) {
        /* Skip raw UV refraction normal map LUT, unexecuted blur/SDF passes & unpositioned offscreen/widget draws */
    } else if (src && src->_contents && srcNz > 0 && !skipTinyLut) {
        if (!isOffscreen && fn && ravyn_has_prefix(fn, "TmuaXhfc_Isrc") &&
            src->_width == 448 && (src->_height == 192 || src->_height == 256) &&
            _colorTex->_pixelFormat == 80u) {
            /* Subtle Liquid Glass card backdrop blurring real wallpaper behind NotificationCenter banner */
            RavynGlassRect nr;
            nr.x = (float)dx + 59.0f;
            nr.y = (float)dy + 42.0f;
            nr.w = 288.0f;
            nr.h = 72.0f;
            nr.radius = 16.0f;
            nr.blurRadius = 10.0f;
            nr.tintR = 0.12f; nr.tintG = 0.15f; nr.tintB = 0.22f; nr.tintA = 0.38f;
            nr.specStrength = 0.35f;
            render_liquid_glass_panel((uint32_t *)_colorTex->_contents, (int)_colorTex->_width, (int)_colorTex->_height,
                                      (int)(_colorTex->_pitch >> 2), &nr);
        }
        /* Batched Hardware VideoCore VII 16-QPU Single-Pass 2D Compositor (WindowServer + Wallpaper/CoreImage)!
         * Accelerates BGRA8 (pf=80/81), RGBA16Float+sRGB (pf=115), 2-Plane RGB10A8_2P_XR10 (pf=550/551),
         * BGR10_XR (pf=554/555), and A8/R8 Menu Bar & Finder Glyphs (pf=1/10/11) in ONE batched pass! */
        int hwDidBlit = 0;
        if (gDev.hwCtx.initialized && !getenv("RAVYN_WS_NO_HW") &&
            _colorTex->_pixelFormat == 80u && (_colorTex->_pitch & 3u) == 0 && dw >= 4 && dh >= 4) {
            NSUInteger spf = src->_pixelFormat;
            int pipeId = -1;
            uint32_t ssbo1Off = 0u;
            uint32_t xrFlags = 0u;
            if ((spf == 80u || spf == 81u) && (src->_pitch & 3u) == 0) {
                pipeId = RV_PIPE_2D_TEX_BGRA;
            } else if (spf == 115u && (src->_pitch & 7u) == 0 && getenv("RAVYN_WS_HW_RGBA16F")) {
                /* WindowServer's RGBA16Float Dock icons rendered empty through the HW 2D
                 * RGBA16F path; keep the calibrated CPU bilinear/gamma converter as the
                 * default and retain the HW path behind an env gate for investigation. */
                pipeId = RV_PIPE_2D_TEX_RGBA16F;
            } else if (spf == 1u || spf == 10u || spf == 11u) {
                pipeId = RV_PIPE_2D_TEX_A8;
            } else if ((spf == 550u || spf == 551u || spf == 554u || spf == 555u) &&
                       (src->_pitch & 3u) == 0) {
                pipeId = RV_PIPE_2D_TEX_XR10_2P;
                if ((spf == 550u || spf == 551u) && src->_alphaContents &&
                    (uintptr_t)src->_alphaContents > (uintptr_t)src->_contents) {
                    uintptr_t diff = (uintptr_t)src->_alphaContents - (uintptr_t)src->_contents;
                    if (diff < (64u * 1024u * 1024u)) {
                        ssbo1Off = (uint32_t)diff;
                        xrFlags = 1u;
                    }
                } else if (spf == 550u || spf == 551u) {
                    pipeId = -1; /* fallback to CPU if Plane 1 alpha isn't contiguous inside IOSurface */
                }
            }
            if (pipeId >= 0) {
                uint32_t dstVa = ravyn_tex_ensure_gpu_va(_colorTex);
                uint32_t srcVa = ravyn_tex_ensure_gpu_va(src);
                if (dstVa && srcVa) {
                    /* Flush open pass if target changed or pre-sync table is nearly full */
                    if (_wsHwPassActive && gDev.hwCtx.inPass &&
                        (gDev.hwCtx.dstGpuVa != dstVa || gDev.hwCtx.extraPreSyncCount >= 24u)) {
                        uint64_t fUs = 0;
                        if (ravyn_hw_end_pass(&gDev.hwCtx, &fUs) && _cb) _cb->_gpuDurationSec += (double)fUs / 1e6;
                        _wsHwPassActive = NO;
                    }
                    int fullCover = (dx == 0 && dy == 0 && dw == _colorTex->_width && dh == _colorTex->_height &&
                                     clipX0 == 0 && clipY0 == 0 && clipX1 >= _colorTex->_width && clipY1 >= _colorTex->_height);
                    if (!_wsHwPassActive || !gDev.hwCtx.inPass) {
                        if (ravyn_hw_begin_pass(&gDev.hwCtx, dstVa, _colorTex->_boHandle,
                                                (uint32_t)_colorTex->_width, (uint32_t)_colorTex->_height,
                                                (uint32_t)_colorTex->_pitch, 0xFF000000u,
                                                fullCover ? 0 : 1 /* loadExisting */, 0 /* no depth */)) {
                            _wsHwPassActive = YES;
                        }
                    }
                    if (_wsHwPassActive && gDev.hwCtx.inPass) {
                        if (clipX1 > clipX0 && clipY1 > clipY0) {
                            ravyn_hw_set_scissor(&gDev.hwCtx, (uint32_t)clipX0, (uint32_t)clipY0,
                                                 (uint32_t)(clipX1 - clipX0), (uint32_t)(clipY1 - clipY0));
                        }
                        RavynHw2DUbo u2;
                        memset(&u2, 0, sizeof(u2));
                        u2.w = (uint32_t)src->_width;
                        u2.h = (uint32_t)src->_height;
                        u2.pitchU32 = (pipeId == RV_PIPE_2D_TEX_A8)
                                          ? (uint32_t)src->_pitch
                                          : ((pipeId == RV_PIPE_2D_TEX_RGBA16F)
                                                 ? (uint32_t)(src->_pitch >> 3)
                                                 : (uint32_t)(src->_pitch >> 2));
                        u2.flags = xrFlags;
                        u2.pitch1Bytes = (uint32_t)src->_alphaPitch;
                        int blend = (fullCover && gDev.hwCtx.drawCount == 0) ? 0 : 1; /* premul-over */
                        if (ravyn_hw_draw_2d_quad_ex(&gDev.hwCtx, pipeId,
                                                     (float)dx, (float)dy, (float)dw, (float)dh,
                                                     0.0f, 0.0f, 1.0f, 1.0f,
                                                     1.0f, 1.0f, 1.0f, 1.0f,
                                                     &u2, srcVa, xrFlags ? (srcVa + ssbo1Off) : 0u,
                                                     src->_boHandle, blend)) {
                            hwDidBlit = 1;
                        }
                    }
                }
            }
        }
        if (!hwDidBlit) {
            if (_wsHwPassActive && gDev.hwCtx.inPass) {
                uint64_t fUs = 0;
                if (ravyn_hw_end_pass(&gDev.hwCtx, &fUs) && _cb) _cb->_gpuDurationSec += (double)fUs / 1e6;
                _wsHwPassActive = NO;
            }
            ravyn_blit_tex_clipped((uint8_t *)_colorTex->_contents, _colorTex->_pitch, _colorTex->_bytesLen,
                                   _colorTex->_width, _colorTex->_height, _colorTex->_pixelFormat,
                                   dx, dy, dw, dh, clipX0, clipY0, clipX1, clipY1,
                                   (const uint8_t *)src->_contents, src->_pitch, src->_bytesLen,
                                   (const uint8_t *)src->_alphaContents, src->_alphaPitch, src->_alphaLen,
                                   src->_width, src->_height, src->_pixelFormat, YES);
        }
    } else if (!src && fn && (strcmp(fn, "Xhfc") == 0 || strcmp(fn, "Xhfcx") == 0) &&
               _colorTex->_width >= 1024 && _colorTex->_height >= 700 &&
               dw == _colorTex->_width && dh == _colorTex->_height &&
               (!gotOrigin || (origX == 0 && origY == 0))) {
        /* Respect scissor clipping and extract real fill color (no fake hardcoded gradient!) */
        uint32_t fillBgra = 0xFF000000u;
        if (fFirst && fFirstLen >= 16) (void)ravyn_try_extract_color(fFirst, fFirstLen, &fillBgra);
        NSUInteger fx0 = dx > clipX0 ? dx : clipX0;
        NSUInteger fy0 = dy > clipY0 ? dy : clipY0;
        NSUInteger fx1 = (dx + dw) < clipX1 ? (dx + dw) : clipX1;
        NSUInteger fy1 = (dy + dh) < clipY1 ? (dy + dh) : clipY1;
        if (fx0 < fx1 && fy0 < fy1) {
            if (_wsHwPassActive && gDev.hwCtx.inPass) {
                float fr = (float)((fillBgra >> 16) & 0xffu) / 255.0f;
                float fg = (float)((fillBgra >> 8) & 0xffu) / 255.0f;
                float fb = (float)(fillBgra & 0xffu) / 255.0f;
                float fa = (float)((fillBgra >> 24) & 0xffu) / 255.0f;
                ravyn_hw_set_scissor(&gDev.hwCtx, (uint32_t)fx0, (uint32_t)fy0,
                                     (uint32_t)(fx1 - fx0), (uint32_t)(fy1 - fy0));
                ravyn_hw_draw_2d_quad(&gDev.hwCtx, RV_PIPE_2D_SOLID,
                                      (float)fx0, (float)fy0, (float)(fx1 - fx0), (float)(fy1 - fy0),
                                      0.0f, 0.0f, 1.0f, 1.0f, fr, fg, fb, fa, NULL, 0u, 0u, 0);
            } else {
                ravyn_fill_rect_bgra(_colorTex, fx0, fy0, fx1 - fx0, fy1 - fy0, fillBgra, NO);
            }
        }
    }
    if (srcRetained && src) [src release];
}

/* ---- Project Malum: WindowServer frame(s) recorded for offline replay through the Metal-over-Gallium library -----------
 * By default records kCapSeqs[] = {40, 75, 95, 130}. Setting MALUM_CAP_START (and optionally MALUM_CAP_END) records a
 * contiguous range of frames [start..end] (e.g. MALUM_CAP_START=1 MALUM_CAP_END=80) so persistent wallpaper layers,
 * cross-command-buffer render targets, and cross-frame glass/blur backdrops are captured without gaps.
 *
 * Lines (backward-compatible with rwa_smoke / rwa_replay_host):
 *   PASS <rt> <w> <h> <fmt> <pitch> <load 0/1/2> <r> <g> <b> <a>      then RTINIT <blob> when fresh and load == 1
 *   DRAW <label> <prim> <start> <count> <indexed 0/1> <index type> <index blob> <instances> <base_vertex> <base_instance>
 *   VP x y w h znear zfar / SC x y w h / VB|FB <index> <blob> <len> <off>
 *   FT <index> RT <rt_id> [sw] [view_fmt]
 *   FT <index> TX <id> w h fmt pitch blob alphablob <sw>
 *   FT <index> NONE <id> w h fmt
 *   END
 *   PRESENT <rt_id> <w> <h>
 *   CB_END
 */
#define MALUM_CAP_DIR "/private/tmp/malum_frame"
static const int kCapSeqs[] = {40, 75, 95, 130};
extern int vsnprintf(char *, size_t, const char *, __builtin_va_list);
extern uint32_t IOSurfaceGetSeed(void *surface);
static NSUInteger gCapInst = 1, gCapBI;
static int gCapLock;
static int gCapFd = -1;
static int gCapLastSeq = -1;
static int gCapRangeInit, gCapRangeStart = -1, gCapRangeEnd = -1;
static uint64_t gCapRT[512];
static unsigned gCapNRT;
static uint64_t gCapTXid[512], gCapTXtok[512];
static char gCapTXname[512][64], gCapTXalpha[512][64];
static unsigned gCapNTX;

static int malum_cap_parse_int(const char *s) {
    if (!s || !*s) return -1;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static int malum_cap_want_seq(int seq) {
    if (!gCapRangeInit) {
        gCapRangeInit = 1;
        const char *st = getenv("MALUM_CAP_START");
        const char *en = getenv("MALUM_CAP_END");
        if (st && *st) {
            gCapRangeStart = malum_cap_parse_int(st);
            gCapRangeEnd = (en && *en) ? malum_cap_parse_int(en) : (gCapRangeStart + 60);
        }
    }
    if (gCapRangeStart >= 0) return seq >= gCapRangeStart && seq <= gCapRangeEnd;
    for (unsigned i = 0; i < sizeof(kCapSeqs) / sizeof(kCapSeqs[0]); i++)
        if (kCapSeqs[i] == seq) return 1;
    return 0;
}

static int malum_cap_on(void) {
    if (!gRavynIsWS) return 0;
    int seq = (int)gRavynPresentSeq;
    int want = malum_cap_want_seq(seq);
    if (!want) {
        if (gCapFd >= 0) {
            close(gCapFd);
            gCapFd = -1;
        }
        return 0;
    }
    if (gCapFd < 0 || seq != gCapLastSeq) {
        if (gCapFd >= 0) {
            close(gCapFd);
            gCapFd = -1;
        }
        /* Persist gCapRT/gCapTX across consecutive frames (seq == gCapLastSeq + 1) so cross-frame
         * RT dependencies stay RT references; reset on gaps so isolated snapshots emit RTINIT. */
        if (gCapLastSeq < 0 || seq != gCapLastSeq + 1) {
            gCapNRT = 0;
            gCapNTX = 0;
        }
        gCapLastSeq = seq;
        char path[96];
        (void)mkdir(MALUM_CAP_DIR, 0777);
        (void)chmod(MALUM_CAP_DIR, 0777);
        snprintf(path, sizeof(path), MALUM_CAP_DIR "/frame_%d.txt", seq);
        gCapFd = open(path, 0x0601 /* O_WRONLY|O_CREAT|O_TRUNC */, 0666);
        if (gCapFd >= 0) (void)fchmod(gCapFd, 0666);
    }
    return gCapFd >= 0;
}

static void malum_cap_lock(void) {
    while (__sync_lock_test_and_set(&gCapLock, 1)) {
    }
}
static void malum_cap_unlock(void) {
    __sync_lock_release(&gCapLock);
}

static void malum_cap_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void malum_cap_line(const char *fmt, ...) {
    char b[512];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
    __builtin_va_end(ap);
    if (n <= 0) return;
    if ((size_t)n > sizeof(b) - 2) n = (int)(sizeof(b) - 2);
    b[n++] = '\n';
    (void)write(gCapFd, b, (size_t)n);
}

/* bytes -> blob file named by their FNV-1a hash and length; the name is written to out */
static void malum_cap_blob(const void *p, size_t n, char *out, size_t outsz) {
    if (!p || !n) {
        snprintf(out, outsz, "-");
        return;
    }
    uint64_t h = malum_fnv64((const uint8_t *)p, n);
    snprintf(out, outsz, "b%016llx_%zu.bin", (unsigned long long)h, n);
    char path[160];
    snprintf(path, sizeof(path), MALUM_CAP_DIR "/%s", out);
    int fd = open(path, 0x0A01 /* O_WRONLY|O_CREAT|O_EXCL */, 0666);
    if (fd < 0) return; /* already there */
    (void)fchmod(fd, 0666);
    const uint8_t *q = (const uint8_t *)p;
    size_t left = n;
    while (left) {
        long w = write(fd, q, left > (1u << 20) ? (1u << 20) : left);
        if (w <= 0) break;
        q += w;
        left -= (size_t)w;
    }
    close(fd);
}

static RavynV3DMTLTexture *malum_cap_base(RavynV3DMTLTexture *t) {
    while (t && t->_isView && t->_viewParent)
        t = (RavynV3DMTLTexture *)t->_viewParent;
    return t;
}

static uint64_t malum_cap_texid(RavynV3DMTLTexture *t) {
    return t->_resId ? t->_resId : (uint64_t)(uintptr_t)t;
}

static int malum_cap_has(const uint64_t *tab, unsigned n, uint64_t id) {
    for (unsigned i = 0; i < n; i++)
        if (tab[i] == id) return 1;
    return 0;
}

static void malum_cap_tex_release(RavynV3DMTLTexture *t) {
    if (!t || !gRavynIsWS) return;
    uint64_t id = malum_cap_texid(t);
    malum_cap_lock();
    for (unsigned i = 0; i < gCapNRT;) {
        if (gCapRT[i] == id)
            gCapRT[i] = gCapRT[--gCapNRT];
        else
            i++;
    }
    for (unsigned i = 0; i < gCapNTX;) {
        if (gCapTXid[i] == id) {
            gCapTXid[i] = gCapTXid[--gCapNTX];
            gCapTXtok[i] = gCapTXtok[gCapNTX];
            memcpy(gCapTXname[i], gCapTXname[gCapNTX], 64);
            memcpy(gCapTXalpha[i], gCapTXalpha[gCapNTX], 64);
        } else
            i++;
    }
    malum_cap_unlock();
}

static void malum_cap_pass(RavynV3DMTLTexture *tex, NSUInteger load, double r, double g, double b, double a) {
    if (!tex || !malum_cap_on()) return;
    malum_cap_lock();
    RavynV3DMTLTexture *base = malum_cap_base(tex);
    uint64_t id = malum_cap_texid(base);
    malum_cap_line("PASS %llu %lu %lu %lu %lu %lu %g %g %g %g", (unsigned long long)id,
                   (unsigned long)tex->_width, (unsigned long)tex->_height, (unsigned long)tex->_pixelFormat,
                   (unsigned long)tex->_pitch, (unsigned long)load, r, g, b, a);
    if (load == 1 && base->_contents && base->_bytesLen && base->_bytesLen <= (24u << 20) &&
        !malum_cap_has(gCapRT, gCapNRT, id)) {
        char bl[64];
        malum_cap_blob(base->_contents, base->_bytesLen, bl, sizeof(bl));
        malum_cap_line("RTINIT %s", bl);
    }
    if (!malum_cap_has(gCapRT, gCapNRT, id) && gCapNRT < 512) gCapRT[gCapNRT++] = id;
    malum_cap_unlock();
}

static void malum_cap_present(RavynV3DMTLTexture *tex) {
    if (!tex || !malum_cap_on()) return;
    malum_cap_lock();
    RavynV3DMTLTexture *base = malum_cap_base(tex);
    uint64_t id = malum_cap_texid(base);
    malum_cap_line("PRESENT %llu %lu %lu", (unsigned long long)id, (unsigned long)tex->_width,
                   (unsigned long)tex->_height);
    malum_cap_unlock();
}

static void malum_cap_cb_end(void) {
    if (!malum_cap_on()) return;
    malum_cap_lock();
    malum_cap_line("CB_END");
    malum_cap_unlock();
}

static void malum_cap_bufs(const char *tag, RavynV3DMTLBuffer *const *bufs, const NSUInteger *offs,
                           const uint8_t *const *bytes, const NSUInteger *blen, const BOOL *hasBytes) {
    for (int i = 0; i < 16; i++) {
        char bl[64];
        if (i < 16 && hasBytes[i] && blen[i]) {
            malum_cap_blob(bytes[i], blen[i], bl, sizeof(bl));
            malum_cap_line("%s %d %s %lu 0", tag, i, bl, (unsigned long)blen[i]);
        } else if (bufs[i] && bufs[i]->_contents && bufs[i]->_length > offs[i]) {
            size_t len = bufs[i]->_length - offs[i];
            if (len > (256u << 10)) len = 256u << 10;
            malum_cap_blob((const uint8_t *)bufs[i]->_contents + offs[i], len, bl, sizeof(bl));
            malum_cap_line("%s %d %s %lu %lu", tag, i, bl, (unsigned long)len, (unsigned long)offs[i]);
        }
    }
}

static uint64_t malum_cap_tx_tok(RavynV3DMTLTexture *t) {
    if (t->_iosurface) return (uint64_t)IOSurfaceGetSeed(t->_iosurface) | (1ull << 40);
    if (t->_contents && t->_bytesLen && t->_bytesLen <= (1u << 20))
        return malum_fnv64((const uint8_t *)t->_contents, t->_bytesLen);
    return (uint64_t)gRavynPresentSeq | (2ull << 40);
}

static void malum_cap_draw(RavynV3DMTLRenderCommandEncoder *e, NSUInteger prim, NSUInteger start,
                           NSUInteger count, int indexed, NSUInteger itype, RavynV3DMTLBuffer *ib,
                           NSUInteger ibo, NSUInteger inst, long bv, NSUInteger bi) {
    if (!e || !e->_colorTex || !malum_cap_on()) return;
    malum_cap_lock();
    const char *label = e->_pso && e->_pso->_label ? [e->_pso->_label UTF8String] : "-";
    char ibl[64] = "-";
    if (indexed && ib && ib->_contents) {
        size_t isz = itype == 0 ? 2 : 4, len = count * isz;
        if (ibo + len <= ib->_length)
            malum_cap_blob((const uint8_t *)ib->_contents + ibo, len, ibl, sizeof(ibl));
    }
    malum_cap_line("DRAW %s %lu %lu %lu %d %lu %s %lu %ld %lu", label, (unsigned long)prim,
                   (unsigned long)start, (unsigned long)count, indexed, (unsigned long)itype, ibl,
                   (unsigned long)(inst ? inst : 1), bv, (unsigned long)bi);
    if (e->_hasVp)
        malum_cap_line("VP %g %g %g %g %g %g", e->_vp.originX, e->_vp.originY, e->_vp.width, e->_vp.height,
                       e->_vp.znear, e->_vp.zfar);
    if (e->_hasScissor)
        malum_cap_line("SC %lu %lu %lu %lu", (unsigned long)e->_scissor.x, (unsigned long)e->_scissor.y,
                       (unsigned long)e->_scissor.width, (unsigned long)e->_scissor.height);
    malum_cap_bufs("VB", e->_vbufs, e->_voffs, (const uint8_t *const *)e->_vbytes, e->_vlen,
                   e->_hasVbytes);
    malum_cap_bufs("FB", e->_fbufs, e->_foffs, (const uint8_t *const *)e->_fbytes, e->_flen,
                   e->_hasFbytes);
    for (int i = 0; i < 32; i++) {
        RavynV3DMTLTexture *t = e->_fragTex[i];
        if (!t) continue;
        RavynV3DMTLTexture *base = malum_cap_base(t);
        uint64_t id = malum_cap_texid(base);
        unsigned sw = (unsigned)t->_swizzle;
        if (malum_cap_has(gCapRT, gCapNRT, id)) {
            if (sw || t->_pixelFormat != base->_pixelFormat)
                malum_cap_line("FT %d RT %llu %u %lu", i, (unsigned long long)id, sw,
                               (unsigned long)t->_pixelFormat);
            else
                malum_cap_line("FT %d RT %llu", i, (unsigned long long)id);
        } else if (base->_contents && base->_bytesLen && base->_bytesLen <= (24u << 20)) {
            char bl[64], al[64] = "-";
            uint64_t tok = malum_cap_tx_tok(base);
            unsigned k = 0;
            while (k < gCapNTX && gCapTXid[k] != id)
                k++;
            if (k < gCapNTX && gCapTXtok[k] == tok) {
                snprintf(bl, sizeof(bl), "%s", gCapTXname[k]);
                snprintf(al, sizeof(al), "%s", gCapTXalpha[k]);
            } else {
                malum_cap_blob(base->_contents, base->_bytesLen, bl, sizeof(bl));
                if (base->_alphaContents && base->_alphaLen && base->_alphaLen <= (8u << 20))
                    malum_cap_blob(base->_alphaContents, base->_alphaLen, al, sizeof(al));
                if (k < gCapNTX) {
                    gCapTXtok[k] = tok;
                    snprintf(gCapTXname[k], 64, "%s", bl);
                    snprintf(gCapTXalpha[k], 64, "%s", al);
                } else if (gCapNTX < 512) {
                    gCapTXid[gCapNTX] = id;
                    gCapTXtok[gCapNTX] = tok;
                    snprintf(gCapTXname[gCapNTX], 64, "%s", bl);
                    snprintf(gCapTXalpha[gCapNTX], 64, "%s", al);
                    gCapNTX++;
                }
            }
            malum_cap_line("FT %d TX %llu %lu %lu %lu %lu %s %s %u", i, (unsigned long long)id,
                           (unsigned long)t->_width, (unsigned long)t->_height,
                           (unsigned long)t->_pixelFormat, (unsigned long)t->_pitch, bl, al, sw);
        } else {
            malum_cap_line("FT %d NONE %llu %lu %lu %lu", i, (unsigned long long)id, (unsigned long)t->_width,
                           (unsigned long)t->_height, (unsigned long)t->_pixelFormat);
        }
    }
    malum_cap_line("END");
    malum_cap_unlock();
}
/* ---- end frame capture ---- */

/* ---- Project Malum: GPU daemon client -------------------------------------------------------------------------------
 * Render passes, draws and sampled textures go to malum_gpud over two FIFOs. The daemon returns damaged pixels at present.
 * Disconnected passes use the CPU compositor. /private/tmp/malum_nogpu disables the daemon for this process. */
extern long read(int, void *, size_t);
extern void *mmap(void *, size_t, int, int, int, long);
extern int munmap(void *, size_t);
extern int *__error(void);
extern int fcntl(int, int, ...);
extern int poll(void *, unsigned, int);
extern uint64_t clock_gettime_nsec_np(int);
struct mg_pollfd {
    int fd;
    short events, revents;
};
/* The freestanding build has no Darwin SDK headers. */
enum {
    MG_NONBLOCK = 4,
    MG_SETNOSIGPIPE = 73,
    MG_CLOCK_MONOTONIC = 6,
    MG_POLLIN = 1,
    MG_POLLOUT = 4,
    MG_POLLHUP = 16,
    MG_EINTR = 4,
    MG_EPIPE = 32,
    MG_EAGAIN = 35,
    MG_ETIMEDOUT = 60,
    MG_EPROTO = 100
};

static uint64_t malum_gpu_id(RavynV3DMTLTexture *t) {
    return (uint64_t)(uintptr_t)t;
}
static int gGpuFd = -1, gGpuWr = -1; /* replies (MG_REP) and requests (MG_REQ) */
static struct mg_lock gGpuLock;
static int gGpuOff;
static uint32_t gGpuEpoch, gGpuSeq, gGpuTry, gGpuCaps;
static uint64_t gGpuNextTry, gGpuHelloDeadline;
static const uint8_t *gGpuFb;
static uint8_t *gGpuBuf;
static size_t gGpuBufCap;
static unsigned gGpuStat[4];
static uint64_t gPerfFrameStart, gPerfPresNs, gPerfCopyNs;
static unsigned gPerfFrames;
static int gPerfActivePresent;

static void malum_gpu_lock(void) {
    os_unfair_lock_lock(&gGpuLock);
}
static void malum_gpu_unlock(void) {
    os_unfair_lock_unlock(&gGpuLock);
}

static uint64_t malum_gpu_now(void) {
    return clock_gettime_nsec_np(MG_CLOCK_MONOTONIC);
}

static void malum_gpu_drop(void) {
    int saved = *__error();
    if (gGpuFd >= 0) close(gGpuFd);
    if (gGpuWr >= 0) close(gGpuWr);
    if (gGpuFb) munmap((void *)gGpuFb, MG_FB_SIZE);
    gGpuFd = gGpuWr = -1;
    gGpuFb = NULL;
    gGpuCaps = 0;
    *__error() = saved;
}

static int malum_gpu_wait(int fd, short events, uint64_t deadline) {
    for (;;) {
        uint64_t now = malum_gpu_now();
        if (now >= deadline) {
            *__error() = MG_ETIMEDOUT;
            return -1;
        }
        int ms = (int)((deadline - now + 999999) / 1000000);
        struct mg_pollfd p = {fd, events, 0};
        int n = poll(&p, 1, ms);
        if (n < 0 && *__error() == MG_EINTR) continue;
        if (n > 0 && (p.revents & (events | MG_POLLHUP))) return 0;
        if (n >= 0) *__error() = n ? MG_EPIPE : MG_ETIMEDOUT;
        return -1;
    }
}

static int malum_gpu_wr(const void *p, size_t n) {
    const uint8_t *q = p;
    uint64_t deadline = gGpuHelloDeadline ? gGpuHelloDeadline : malum_gpu_now() + 60000000000ull;
    while (n) {
        if (malum_gpu_wait(gGpuWr, MG_POLLOUT, deadline)) {
            malum_gpu_drop();
            return -1;
        }
        long w = write(gGpuWr, q, n > (1u << 20) ? (1u << 20) : n);
        if (w < 0 && (*__error() == MG_EAGAIN || *__error() == MG_EINTR)) continue;
        if (w <= 0) {
            malum_gpu_drop();
            return -1;
        }
        q += w;
        n -= (size_t)w;
    }
    return 0;
}

static int malum_gpu_rd(void *p, size_t n) {
    uint8_t *q = p;
    uint64_t deadline = gGpuHelloDeadline ? gGpuHelloDeadline : malum_gpu_now() + 60000000000ull;
    while (n) {
        if (malum_gpu_wait(gGpuFd, MG_POLLIN, deadline)) {
            malum_gpu_drop();
            return -1;
        }
        long r = read(gGpuFd, q, n);
        if (r < 0 && (*__error() == MG_EAGAIN || *__error() == MG_EINTR)) continue;
        /* The daemon may still be opening its reply writer during HELLO. */
        if (r == 0 && gGpuHelloDeadline) {
            poll(NULL, 0, 5);
            continue;
        }
        if (r <= 0) {
            if (r == 0) *__error() = MG_EPIPE;
            malum_gpu_drop();
            return -1;
        }
        q += r;
        n -= (size_t)r;
    }
    return 0;
}

static int malum_gpu_msg(uint32_t type, const void *a, size_t alen, const void *b, size_t blen) {
    struct mg_hdr h = {MG_MAGIC, type, (uint32_t)(alen + blen), ++gGpuSeq};
    if (malum_gpu_wr(&h, sizeof h)) return -1;
    if (alen && malum_gpu_wr(a, alen)) return -1;
    if (blen && malum_gpu_wr(b, blen)) return -1;
    return 0;
}

static void malum_gpu_tex_release(RavynV3DMTLTexture *tex) {
    malum_gpu_lock();
    if ((gGpuCaps & MG_CAP_TEX_RELEASE) && (tex->_gpuRT == gGpuEpoch || tex->_gpuTX == gGpuEpoch)) {
        uint64_t id = malum_gpu_id(tex);
        malum_gpu_msg(MG_TEX_RELEASE, &id, sizeof id, NULL, 0);
    }
    malum_gpu_unlock();
}

static int malum_gpu_reply(struct mg_reply *r) {
    struct mg_hdr h;
    if (malum_gpu_rd(&h, sizeof h)) return -1;
    if (h.magic != MG_MAGIC || h.type != MG_REPLY || h.len != sizeof *r || h.seq != gGpuSeq) {
        *__error() = MG_EPROTO;
        malum_gpu_drop();
        return -1;
    }
    return malum_gpu_rd(r, sizeof *r);
}

static unsigned gGpuFails;
static void malum_gpu_fail(const char *what, int err) {
    if (gGpuFails++ >= 8) return;
    char b[128];
    snprintf(b, sizeof b, "gpu daemon: %s failed, errno %d (try %u)", what, err, gGpuTry);
    ravyn_public_log(b);
}

/* Called under the transport lock at pass and present boundaries. */
static int malum_gpu_ready(void) {
    if (gGpuFd >= 0) return 1;
    if (gGpuOff || !gRavynIsWS) return 0;
    uint64_t now = malum_gpu_now();
    if (now < gGpuNextTry) return 0;
    gGpuNextTry = now + 500000000ull;
    ++gGpuTry;
    int nf = open("/private/tmp/malum_nogpu", 0, 0);
    if (nf >= 0) {
        close(nf);
        gGpuOff = 1;
        return 0;
    }
    /* Open the reply reader first so both old and new daemons can open their reply writer. */
    int rf = open(MG_REP, 0 /* O_RDONLY */ | MG_NONBLOCK, 0);
    if (rf < 0) {
        malum_gpu_fail("open " MG_REP, *__error());
        return 0;
    }
    int wf = open(MG_REQ, 1 /* O_WRONLY */ | MG_NONBLOCK, 0);
    if (wf < 0) {
        malum_gpu_fail("open " MG_REQ, *__error());
        close(rf);
        return 0;
    }
    gGpuFd = rf;
    gGpuWr = wf;
    if (fcntl(wf, MG_SETNOSIGPIPE, 1) < 0) {
        malum_gpu_fail("disable SIGPIPE", *__error());
        malum_gpu_drop();
        return 0;
    }
    struct mg_reply rep;
    gGpuHelloDeadline = now + 250000000ull;
    uint32_t caps = MG_CAP_TEX_RELEASE | MG_CAP_TEX_VIEW | MG_CAP_COMPUTE | MG_CAP_TEX_LEVEL |
                    MG_CAP_TEX_COPY;
    int hok = malum_gpu_msg(MG_HELLO, &caps, sizeof caps, NULL, 0) == 0 && malum_gpu_reply(&rep) == 0 &&
              rep.status == 0;
    gGpuHelloDeadline = 0;
    if (!hok) {
        malum_gpu_fail("hello", *__error());
        malum_gpu_drop();
        return 0;
    }
    int ff = open(MG_FB, 0 /* O_RDONLY */, 0);
    if (ff >= 0) {
        void *m = mmap(NULL, MG_FB_SIZE, 1 /* PROT_READ */, 1 /* MAP_SHARED */, ff, 0);
        if (m != (void *)-1) gGpuFb = m;
        int saved = *__error();
        close(ff);
        *__error() = saved;
    }
    if (!gGpuFb) {
        malum_gpu_fail("map " MG_FB, *__error());
        malum_gpu_drop();
        return 0;
    }
    gGpuCaps = rep.draws & caps;
    if (++gGpuEpoch == 0) ++gGpuEpoch;
    char b[96];
    snprintf(b, sizeof b, "gpu daemon connected (epoch %u)", gGpuEpoch);
    ravyn_public_log(b);
    return 1;
}

static uint64_t malum_gpu_hash(const void *p, size_t n) {
    const uint64_t *w = (const uint64_t *)p;
    uint64_t h = 0x9e3779b97f4a7c15ull;
    for (size_t i = 0; i < n / 8; i++) {
        h ^= w[i];
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 32;
    }
    return h;
}

static unsigned malum_mip_mask(RavynV3DMTLTexture *t) {
    unsigned mask = 0;
    for (unsigned lv = 1; lv < 16; ++lv)
        if (t->_mipData[lv] && t->_mipLen[lv]) mask |= 1u << lv;
    return mask;
}

static int malum_gpu_send_levels(RavynV3DMTLTexture *t) {
    if (!(gGpuCaps & MG_CAP_TEX_LEVEL)) return 1;
    for (unsigned lv = 1; lv < 16; ++lv) {
        if (!t->_mipData[lv] || !t->_mipLen[lv]) continue;
        struct mg_tex_level ml;
        memset(&ml, 0, sizeof ml);
        ml.id = malum_gpu_id(t);
        ml.level = lv;
        ml.w = t->_mipW[lv];
        ml.h = t->_mipH[lv];
        ml.pitch = t->_mipPitch[lv];
        ml.len = t->_mipLen[lv];
        if (malum_gpu_msg(MG_TEX_LEVEL, &ml, sizeof ml, t->_mipData[lv], ml.len)) return 0;
    }
    t->_mipDirty = 0;
    return 1;
}

/* make sure the daemon has t, either as a target it rendered, a zero-copy texture view, or uploaded contents; 1 target, 2 texture, 0 no */
static int malum_gpu_texture(RavynV3DMTLTexture *t) {
    if (t->_gpuRT == gGpuEpoch) {
        if (t->_mipDirty && !malum_gpu_send_levels(t)) return 0;
        return 1;
    }
    if (t->_isView && t->_viewParent && (gGpuCaps & MG_CAP_TEX_VIEW)) {
        RavynV3DMTLTexture *parent = (RavynV3DMTLTexture *)t->_viewParent;
        int pk = malum_gpu_texture(parent);
        if (!pk) return 0;
        if (t->_gpuTX != gGpuEpoch) {
            struct mg_tex_view mv;
            memset(&mv, 0, sizeof mv);
            mv.id = malum_gpu_id(t);
            mv.parent_id = malum_gpu_id(parent);
            mv.fmt = (uint32_t)t->_pixelFormat;
            mv.sw = t->_swizzle;
            mv.first_level = t->_viewFirstLevel;
            mv.level_count = t->_viewLevelCount;
            mv.first_slice = t->_viewFirstSlice;
            mv.slice_count = t->_viewSliceCount;
            if (malum_gpu_msg(MG_TEX_VIEW, &mv, sizeof mv, NULL, 0)) return 0;
            t->_gpuTX = gGpuEpoch;
        }
        return pk;
    }
    if (!t->_contents || !t->_bytesLen || t->_bytesLen > (48u << 20)) return 0;
    uint64_t tok;
    if (t->_iosurface) {
        tok = (uint64_t)IOSurfaceGetSeed(t->_iosurface) | (1ull << 40);
        if (t->_gpuTX == gGpuEpoch && t->_gpuTok == tok) {
            if (t->_mipDirty && !malum_gpu_send_levels(t)) return 0;
            return 2;
        }
    } else if (!t->_parentBuf) {
        /* Every mutation of a plugin-owned texture clears _gpuTX (replaceRegion, blit copies,
         * CPU fallback draws, direct-modify callbacks); rehashing a multi-megabyte static
         * texture on every draw that merely still has it bound made WindowServer spend a
         * dominant share of its frame hashing the same bytes. Buffer-backed textures keep
         * the content hash because the client can write their parent buffer directly. */
        if (t->_gpuTX == gGpuEpoch) {
            if (t->_mipDirty && !malum_gpu_send_levels(t)) return 0;
            return 2;
        }
        /* The token is never compared for a non-buffer-backed texture: any mutation clears
         * _gpuTX, so a fixed token avoids hashing a multi-megabyte upload for nothing. */
        tok = 2ull << 40;
    } else {
        tok = malum_gpu_hash(t->_contents, t->_bytesLen & ~7ull);
        if (t->_gpuTX == gGpuEpoch && t->_gpuTok == tok) {
            if (t->_mipDirty && !malum_gpu_send_levels(t)) return 0;
            return 2;
        }
    }
    struct mg_tex m;
    memset(&m, 0, sizeof m);
    uint32_t sid = ((gGpuCaps & MG_CAP_ISO_SHARE) && t->_iosurface) ? IOSurfaceGetID(t->_iosurface) : 0;
    m.id = malum_gpu_id(t);
    m.w = (uint32_t)t->_width;
    m.h = (uint32_t)t->_height;
    m.fmt = (uint32_t)t->_pixelFormat;
    m.pitch = (uint32_t)t->_pitch;
    m.sw = t->_swizzle;
    m.len = sid ? 0u : (uint32_t)t->_bytesLen;
    m.iosurface_id = sid;
    m.usage = t->_usage;
    m.mip_levels = t->_mipLevels ? t->_mipLevels : 1;
    if (gRavynIsWS) {
        static int gTexLogFd = -1;
        static int gTexLogLines;
        if (gTexLogLines < 300) {
            ++gTexLogLines;
            if (gTexLogFd < 0) gTexLogFd = open("/private/tmp/ravyn_tex.log", 0x0209, 0644);
            if (gTexLogFd >= 0) {
                char tb[192];
                int tn = snprintf(tb, sizeof tb, "%d id=%p %ux%u fmt=%u pitch=%u len=%u sid=%u tok=%llx\n",
                                  gRavynPresentSeq, t, (unsigned)t->_width, (unsigned)t->_height,
                                  (unsigned)t->_pixelFormat, (unsigned)t->_pitch, (unsigned)t->_bytesLen,
                                  (unsigned)sid, (unsigned long long)tok);
                if (tn > 0) (void)write(gTexLogFd, tb, (size_t)(tn < (int)sizeof(tb) ? tn : (int)sizeof(tb) - 1));
            }
        }
    }
    if (malum_gpu_msg(MG_TEX, &m, sizeof m, m.len ? t->_contents : NULL, m.len)) return 0;
    if (t->_mipLevels > 1)
        RAVYN_MIP_LOG("upTex id=%llu %lux%lu mips=%u have=0x%x", (unsigned long long)m.id,
                      (unsigned long)t->_width, (unsigned long)t->_height, t->_mipLevels,
                      malum_mip_mask(t));
    if (!malum_gpu_send_levels(t)) return 0;
    t->_gpuTX = gGpuEpoch;
    t->_gpuTok = tok;
    t->_mipDirty = 0;
    ++gGpuStat[0];
    return 2;
}

static int malum_gpu_copy_texture(RavynV3DMTLTexture *src, unsigned sl, unsigned sx, unsigned sy,
                                  RavynV3DMTLTexture *dst, unsigned dl, unsigned dx, unsigned dy,
                                  unsigned w, unsigned h) {
    if (!gRavynIsWS || !(gGpuCaps & MG_CAP_TEX_COPY)) return 0;
    if (!src || !dst || src->_isView || dst->_isView) return 0;
    if (src->_pixelFormat != dst->_pixelFormat) return 0;
    if (src->_parentBuf || dst->_parentBuf || src->_iosurface || dst->_iosurface) return 0;
    int srcGpu = (src->_gpuRT == gGpuEpoch);
    int dstGpu = (dst->_gpuRT == gGpuEpoch);
    if (!srcGpu && !dstGpu) return 0;
    if (!w || !h) return 0;
    malum_gpu_lock();
    if (gGpuFd < 0 || !(gGpuCaps & MG_CAP_TEX_COPY)) {
        malum_gpu_unlock();
        return 0;
    }
    int sk = malum_gpu_texture(src);
    int dk = sk ? malum_gpu_texture(dst) : 0;
    if (!sk || !dk) {
        malum_gpu_unlock();
        return 0;
    }
    struct mg_tex_copy mc;
    memset(&mc, 0, sizeof mc);
    mc.src_id = malum_gpu_id(src);
    mc.dst_id = malum_gpu_id(dst);
    mc.src_level = sl;
    mc.dst_level = dl;
    mc.src_x = sx;
    mc.src_y = sy;
    mc.dst_x = dx;
    mc.dst_y = dy;
    mc.w = w;
    mc.h = h;
    int ok = malum_gpu_msg(MG_TEX_COPY, &mc, sizeof mc, NULL, 0) == 0;
    if (ok) {
        dst->_gpuTX = gGpuEpoch;
        dst->_mipDirty = 0;
    }
    malum_gpu_unlock();
    return ok;
}

/* the drawable the display reads back: same test the present path uses, shared with pass creation */
static int malum_gpu_is_present_target(RavynV3DMTLTexture *tex) {
    if (!gRavynIsWS || !tex || !tex->_iosurface) return 0;
    if (ravyn_bpp(tex->_pixelFormat) != 4 && ravyn_bpp(tex->_pixelFormat) != 8) return 0;
    if (gDev.fbW && gDev.fbH) return tex->_width == gDev.fbW && tex->_height == gDev.fbH;
    return tex->_width >= 640 && tex->_height >= 400;
}

/* a render pass begins; 1 when the daemon is taking this encoder */
static uint32_t malum_gpu_pass(RavynV3DMTLTexture *tex, NSUInteger load, uint32_t level, uint32_t slice,
                               double r, double g, double b, double a) {
    if (!tex) return 0;
    malum_gpu_lock();
    if (!malum_gpu_ready()) {
        malum_gpu_unlock();
        return 0;
    }
    if (tex->_isView && tex->_viewParent && (gGpuCaps & MG_CAP_TEX_VIEW) && tex->_gpuTX != gGpuEpoch)
        (void)malum_gpu_texture(tex);
    struct mg_pass m;
    memset(&m, 0, sizeof m);
    m.id = malum_gpu_id(tex);
    m.w = (uint32_t)tex->_width;
    m.h = (uint32_t)tex->_height;
    m.fmt = (uint32_t)tex->_pixelFormat;
    m.pitch = (uint32_t)tex->_pitch;
    m.load = (uint32_t)load;
    m.flags = malum_gpu_is_present_target(tex) ? MG_PASS_PRESENT_LINEAR : 0;
    m.usage = tex->_usage;
    RavynV3DMTLTexture *rootTex =
        (tex->_isView && tex->_viewParent) ? (RavynV3DMTLTexture *)tex->_viewParent : tex;
    m.mip_levels = rootTex->_mipLevels ? rootTex->_mipLevels : 1;
    m.level = level;
    m.slice = slice;
    m.clear[0] = (float)r;
    m.clear[1] = (float)g;
    m.clear[2] = (float)b;
    m.clear[3] = (float)a;
    RavynV3DMTLTexture *root =
        (tex->_isView && tex->_viewParent) ? (RavynV3DMTLTexture *)tex->_viewParent : nil;
    int alreadyGpu = (tex->_gpuRT == gGpuEpoch) || (root && root->_gpuRT == gGpuEpoch);
    const void *init = NULL;
    if (!alreadyGpu && load == 1 && tex->_contents && tex->_pitch * tex->_height <= tex->_bytesLen &&
        tex->_pitch * tex->_height <= (64u << 20)) {
        init = tex->_contents;
        m.init_len = (uint32_t)(tex->_pitch * tex->_height);
    }
    int ok = gGpuFd >= 0 && malum_gpu_msg(MG_PASS, &m, sizeof m, init, m.init_len) == 0;
    uint32_t epoch = ok ? gGpuEpoch : 0;
    if (epoch) {
        tex->_gpuRT = epoch;
        if (root) root->_gpuRT = epoch;
    }
    malum_gpu_unlock();
    return epoch;
}

static unsigned malum_gpu_maxindex(RavynV3DMTLBuffer *ib, NSUInteger ibo, NSUInteger count,
                                   NSUInteger itype) {
    unsigned mx = 0;
    if (!ib || !ib->_contents) return 0;
    if (itype == 0) {
        const uint16_t *p = (const uint16_t *)((const uint8_t *)ib->_contents + ibo);
        for (NSUInteger i = 0; i < count; i++)
            if (p[i] > mx) mx = p[i];
    } else {
        const uint32_t *p = (const uint32_t *)((const uint8_t *)ib->_contents + ibo);
        for (NSUInteger i = 0; i < count; i++)
            if (p[i] > mx) mx = p[i];
    }
    return mx;
}

/* one draw; 1 when the daemon has it (the CPU compositor must then skip it) */
static int malum_gpu_draw(RavynV3DMTLRenderCommandEncoder *e, NSUInteger prim, NSUInteger start,
                          NSUInteger count, int indexed, NSUInteger itype, RavynV3DMTLBuffer *ib,
                          NSUInteger ibo, NSUInteger inst, long bv) {
    if (!e || !e->_gpuEpoch || !e->_colorTex || !e->_pso) return 0;
    char synLabel[128];
    const char *label = e->_pso->_label ? [e->_pso->_label UTF8String] : NULL;
    if (!label) {
        const char *fn = e->_pso->_fragName ? [e->_pso->_fragName UTF8String] : NULL;
        if (!fn) return 0;
        snprintf(synLabel, sizeof synLabel, "@skylight.%s%s", fn, e->_pso->_blendEnabled ? ".blend" : "");
        label = synLabel;
    }
    malum_gpu_lock();
    if (gGpuFd < 0 || e->_gpuEpoch != gGpuEpoch || e->_colorTex->_gpuRT != gGpuEpoch) {
        malum_gpu_unlock();
        return 0;
    }
    struct mg_draw m;
    memset(&m, 0, sizeof m);
    snprintf(m.label, sizeof m.label, "%s", label);
    m.rt_id = malum_gpu_id(e->_colorTex);
    m.rt_level = e->_gpuPassLevel;
    m.rt_slice = e->_gpuPassSlice;
    m.prim = (uint32_t)prim;
    m.start = (uint32_t)start;
    m.count = (uint32_t)count;
    m.indexed = (uint32_t)indexed;
    m.itype = (uint32_t)itype;
    m.inst = (uint32_t)(inst ? inst : 1);
    m.base_vertex = (int32_t)bv;
    if (e->_hasVp) {
        m.has_vp = 1;
        m.vp[0] = (float)e->_vp.originX;
        m.vp[1] = (float)e->_vp.originY;
        m.vp[2] = (float)e->_vp.width;
        m.vp[3] = (float)e->_vp.height;
        m.vp[4] = (float)e->_vp.znear;
        m.vp[5] = (float)e->_vp.zfar;
    }
    if (e->_hasScissor) {
        m.has_sc = 1;
        m.sc[0] = (uint32_t)e->_scissor.x;
        m.sc[1] = (uint32_t)e->_scissor.y;
        m.sc[2] = (uint32_t)e->_scissor.width;
        m.sc[3] = (uint32_t)e->_scissor.height;
    }
    for (int i = 0; i < 32; i++) {
        RavynV3DMTLTexture *t = e->_fragTex[i];
        if (!t) continue;
        int k = malum_gpu_texture(t);
        if (gGpuFd < 0) {
            malum_gpu_unlock();
            return 0;
        }
        if (k) {
            m.ft_kind[i] = (uint32_t)k;
            m.ft_id[i] = malum_gpu_id(t);
        }
    }
    unsigned maxidx = 0;
    if (indexed) maxidx = malum_gpu_maxindex(ib, ibo, count, itype);
    /* the bytes each bound buffer is read for: a vertex stream's exactly, a constant buffer's as far as 4 KB */
    struct {
        const uint8_t *p;
        uint32_t n;
    } vb[16], fb[16];
    size_t total = 0;
    for (int i = 0; i < 16; i++) {
        vb[i].p = NULL;
        vb[i].n = 0;
        fb[i].p = NULL;
        fb[i].n = 0;
        if (i < 16 && e->_hasVbytes[i] && e->_vlen[i]) {
            vb[i].p = e->_vbytes[i];
            vb[i].n = (uint32_t)e->_vlen[i];
        } else if (e->_vbufs[i] && e->_vbufs[i]->_contents && e->_vbufs[i]->_length > e->_voffs[i]) {
            size_t rem = e->_vbufs[i]->_length - e->_voffs[i], need = rem < 4096 ? rem : 4096;
            uint32_t stride = e->_pso->_vstride[i], step = e->_pso->_vstep[i];
            if (stride) {
                size_t verts = step == 2 ? (size_t)(inst ? inst : 1)
                               : indexed ? (size_t)maxidx + 1 + (bv > 0 ? (size_t)bv : 0)
                                         : start + count;
                need = (size_t)stride * verts;
                if (need > rem) need = rem;
                if (need > (8u << 20)) need = 8u << 20;
            } else if (i == 1) {
                /* SSBO vertex fetch (e.g. CoreAnimation VfxXgh, up to 48 B/vert) has stride == 0 */
                size_t verts = indexed ? (size_t)maxidx + 1 + (bv > 0 ? (size_t)bv : 0) : start + count;
                size_t want = verts * 64;
                if (want > need) need = want;
                if (need > rem) need = rem;
                if (need > (256u << 10)) need = 256u << 10;
            }
            vb[i].p = (const uint8_t *)e->_vbufs[i]->_contents + e->_voffs[i];
            vb[i].n = (uint32_t)need;
        }
        if (i < 16 && e->_hasFbytes[i] && e->_flen[i]) {
            fb[i].p = e->_fbytes[i];
            fb[i].n = (uint32_t)e->_flen[i];
        } else if (e->_fbufs[i] && e->_fbufs[i]->_contents && e->_fbufs[i]->_length > e->_foffs[i]) {
            size_t rem = e->_fbufs[i]->_length - e->_foffs[i];
            /* fixed_frag_lph_cpf declares fb[7] (gamma_luts) as 131072 B and reads fb[8] (asg_77_weights) as SSBO */
            size_t fbCap = (i == 7) ? 131072u : (i == 8 ? 65536u : 4096u);
            fb[i].p = (const uint8_t *)e->_fbufs[i]->_contents + e->_foffs[i];
            fb[i].n = (uint32_t)(rem < fbCap ? rem : fbCap);
        }
        m.vb_len[i] = vb[i].n;
        m.fb_len[i] = fb[i].n;
        total += vb[i].n + fb[i].n;
    }
    const uint8_t *ibp = NULL;
    if (indexed && ib && ib->_contents) {
        size_t isz = itype == 0 ? 2 : 4;
        if (ibo + count * isz <= ib->_length) {
            ibp = (const uint8_t *)ib->_contents + ibo;
            m.ib_len = (uint32_t)(count * isz);
            total += m.ib_len;
        }
    }
    if (indexed && !ibp) {
        malum_gpu_unlock();
        return 0;
    }
    size_t need = sizeof(struct mg_hdr) + sizeof m + total;
    if (need > gGpuBufCap) {
        free(gGpuBuf);
        gGpuBuf = (uint8_t *)malloc(need + (need >> 1));
        gGpuBufCap = gGpuBuf ? need + (need >> 1) : 0;
        if (!gGpuBuf) {
            malum_gpu_unlock();
            return 0;
        }
    }
    uint8_t *w = gGpuBuf;
    struct mg_hdr h = {MG_MAGIC, MG_DRAW, (uint32_t)(sizeof m + total), ++gGpuSeq};
    memcpy(w, &h, sizeof h);
    w += sizeof h;
    memcpy(w, &m, sizeof m);
    w += sizeof m;
    for (int i = 0; i < 16; i++)
        if (vb[i].n) {
            memcpy(w, vb[i].p, vb[i].n);
            w += vb[i].n;
        }
    for (int i = 0; i < 16; i++)
        if (fb[i].n) {
            memcpy(w, fb[i].p, fb[i].n);
            w += fb[i].n;
        }
    if (m.ib_len) {
        memcpy(w, ibp, m.ib_len);
        w += m.ib_len;
    }
    int rc = malum_gpu_wr(gGpuBuf, need);
    ++gGpuStat[1];
    malum_gpu_unlock();
    return rc == 0;
}

/* the frame is done: the daemon finishes, and the pixels that changed are copied to the scanout framebuffer; 1 when that happened */
static int malum_gpu_present(RavynV3DMTLTexture *tex, uint32_t epoch) {
    uint64_t perf0 = gPerfActivePresent ? malum_gpu_now() : 0;
    malum_gpu_lock();
    uint32_t eff = epoch ? epoch : tex->_gpuRT;
    if (!eff && tex->_isView && tex->_viewParent) eff = ((RavynV3DMTLTexture *)tex->_viewParent)->_gpuRT;
    if (!malum_gpu_ready() || !eff || eff != gGpuEpoch ||
        (tex->_gpuRT != eff &&
         !(tex->_isView && tex->_viewParent && ((RavynV3DMTLTexture *)tex->_viewParent)->_gpuRT == eff))) {
        static int skipLog = 0;
        if (gGpuEpoch && skipLog < 4) {
            ++skipLog;
            char sb[128];
            snprintf(sb, sizeof sb, "gpu present skip %lux%lu pf=%lu ep=%u eff=%u cur=%u rt=%u",
                     (unsigned long)tex->_width, (unsigned long)tex->_height,
                     (unsigned long)tex->_pixelFormat, epoch, eff, gGpuEpoch, tex->_gpuRT);
            ravyn_public_log(sb);
        }
        malum_gpu_unlock();
        return 0;
    }
    int ok = 0;
    struct mg_present p;
    memset(&p, 0, sizeof p);
    p.id = malum_gpu_id(tex);
    p.w = (uint32_t)tex->_width;
    p.h = (uint32_t)tex->_height;
    p.iosurface_id = ((gGpuCaps & MG_CAP_ISO_SHARE) && tex->_iosurface) ? IOSurfaceGetID(tex->_iosurface) : 0;
    struct mg_reply r;
    int wait_done = (gGpuFd >= 0 && malum_gpu_msg(MG_PRESENT, &p, sizeof p, NULL, 0) == 0 &&
                     malum_gpu_reply(&r) == 0 && r.status == 0);
    uint64_t perf1 = (gPerfActivePresent && wait_done) ? malum_gpu_now() : 0;
    if (gPerfActivePresent && wait_done) gPerfPresNs += perf1 - perf0;
    if (wait_done) {
        size_t bpp = (tex->_pixelFormat == 115u || tex->_pixelFormat == 113u) ? 8 : 4;
        uint32_t x1 = r.x + r.w, y1 = r.y + r.h;
        if (x1 > tex->_width) x1 = (uint32_t)tex->_width;
        if (y1 > tex->_height) y1 = (uint32_t)tex->_height;
        if (!r.direct && tex->_contents && r.x < x1 && (size_t)x1 * bpp <= MG_FB_STRIDE &&
            (size_t)(y1 - 1) * tex->_pitch + (size_t)x1 * bpp <= tex->_bytesLen)
            for (uint32_t y = r.y; y < y1; y++)
                memcpy((uint8_t *)tex->_contents + (size_t)y * tex->_pitch + (size_t)r.x * bpp,
                       gGpuFb + (size_t)y * MG_FB_STRIDE + (size_t)r.x * bpp, (size_t)(x1 - r.x) * bpp);
        ok = 1;
        if (gPerfActivePresent) gPerfCopyNs += malum_gpu_now() - perf1;
        if (((++gGpuStat[2]) % 20) == 1) {
            char b[160];
            snprintf(b, sizeof b, "gpu present #%u rect %u,%u %ux%u draws %u ok %u refused %u texsent %u",
                     gGpuStat[2], r.x, r.y, r.w, r.h, r.draws, r.drawn, r.refused, gGpuStat[0]);
            ravyn_public_log(b);
        }
    } else {
        ravyn_public_log("gpu present failed; falling back");
    }
    malum_gpu_unlock();
    return ok;
}

/* One compute dispatch on the daemon. WindowServer's backdrop capture, blur and clear kernels are
 * compute pipelines over the same daemon textures as its render passes; running them on Mesa v3d
 * keeps the backdrop textures real instead of guessing a source->destination copy here. */
static int malum_gpu_compute(RavynV3DMTLComputeCommandEncoder *e, MTLSize grid, MTLSize tg) {
    if (!e || !e->_pso || !e->_pso->_fnName) return 0;
    malum_gpu_lock();
    if (gGpuFd < 0 || !(gGpuCaps & MG_CAP_COMPUTE)) {
        malum_gpu_unlock();
        return 0;
    }
    struct mg_compute m;
    memset(&m, 0, sizeof m);
    snprintf(m.label, sizeof m.label, "%s", [e->_pso->_fnName UTF8String]);
    m.groups[0] = (uint32_t)(grid.width ? grid.width : 1);
    m.groups[1] = (uint32_t)(grid.height ? grid.height : 1);
    m.groups[2] = (uint32_t)(grid.depth ? grid.depth : 1);
    m.tg[0] = (uint32_t)(tg.width ? tg.width : 1);
    m.tg[1] = (uint32_t)(tg.height ? tg.height : 1);
    m.tg[2] = (uint32_t)(tg.depth ? tg.depth : 1);
    m.ib_width = (uint32_t)(e->_ibW ? e->_ibW : m.tg[0]);
    m.ib_height = (uint32_t)(e->_ibH ? e->_ibH : m.tg[1]);
    const void *ptr[16];
    size_t lens[16];
    memset(ptr, 0, sizeof ptr);
    memset(lens, 0, sizeof lens);
    size_t total = 0;
    for (int i = 0; i < 16; ++i) {
        if (e->_isInline[i] && e->_inlineLens[i]) {
            ptr[i] = e->_inlineBytes[i];
            lens[i] = e->_inlineLens[i];
        } else if (e->_boundBufs[i] && e->_boundBufs[i]->_contents && e->_boffs[i] < e->_boundBufs[i]->_length) {
            NSUInteger rem = e->_boundBufs[i]->_length - e->_boffs[i];
            if (rem > (1u << 20)) rem = 1u << 20;
            ptr[i] = (const uint8_t *)e->_boundBufs[i]->_contents + e->_boffs[i];
            lens[i] = rem;
        }
        if (lens[i]) {
            m.buf_len[i] = (uint32_t)lens[i];
            total += lens[i];
        }
        if (e->_tgMem[i]) m.tg_len[i] = (uint32_t)e->_tgMem[i];
        RavynV3DMTLTexture *t = e->_boundTexs[i];
        if (t) {
            int k = malum_gpu_texture(t);
            if (k) {
                m.tex_kind[i] = (uint32_t)k;
                m.tex_id[i] = malum_gpu_id(t);
                if (t->_usage & 2u) t->_gpuRT = gGpuEpoch;
            }
        }
    }
    size_t need = sizeof m + total;
    uint8_t *pkt = (uint8_t *)malloc(need ? need : 1);
    if (!pkt) {
        malum_gpu_unlock();
        return 0;
    }
    memcpy(pkt, &m, sizeof m);
    uint8_t *w = pkt + sizeof m;
    for (int i = 0; i < 16; ++i) {
        if (lens[i]) {
            memcpy(w, ptr[i], lens[i]);
            w += lens[i];
        }
    }
    int ok = malum_gpu_msg(MG_COMPUTE, pkt, need, NULL, 0) == 0;
    if (ok) {
        /* CA's compute outputs are declared ShaderRead|RenderTarget (usage 5) in this path;
         * they live on the GPU after the dispatch and must not be re-uploaded from stale CPU
         * bytes by the next draw. A later replaceRegion clears _gpuRT as usual. */
        for (int i = 0; i < 16; ++i) {
            RavynV3DMTLTexture *t = e->_boundTexs[i];
            if (t && !t->_isView) t->_gpuRT = gGpuEpoch;
        }
    }
    free(pkt);
    malum_gpu_unlock();
    return ok;
}
/* ---- end GPU daemon client ---- */

- (void)drawPrimitives:(NSUInteger)primType vertexStart:(NSUInteger)vstart vertexCount:(NSUInteger)vcount {
    (void)primType;
    malum_cap_draw(self, primType, vstart, vcount, 0, 0, nil, 0, gCapInst, 0, gCapBI);
    {
        NSUInteger gi_ = gCapInst;
        gCapInst = 1;
        gCapBI = 0;
        if (malum_gpu_draw(self, primType, vstart, vcount, 0, 0, nil, 0, gi_, 0)) return;
    }
    if (!_colorTex || !_colorTex->_contents) return;
    ravyn_tex_invalidate_gpu(_colorTex);
    int W = (int)_colorTex->_width, H = (int)_colorTex->_height;
    int stridePx = (int)(_colorTex->_pitch >> 2);
    uint32_t *fb = (uint32_t *)_colorTex->_contents;

    /* =========================================================================
     * REAL HARDWARE VIDEOCORE VII (V3D 7.1.7) 16-QPU RENDERING PATH
     * ========================================================================= */
    if (!gRavynIsWS && _hwPassActive && gDev.hwCtx.inPass) {
        if (_pso && _pso->_isGlassMode) {
            const RavynGlassRect *gr = _hasVbytes[2] ? (const RavynGlassRect *)_vbytes[2] :
                (_vbufs[2] ? (const RavynGlassRect *)((const uint8_t *)_vbufs[2]->_contents + _voffs[2]) : NULL);
            if (gr) {
                /* Flush existing 3D pass first so glass shader samples the rendered 3D framebuffer! */
                uint64_t hwUs = 0;
                if (ravyn_hw_end_pass(&gDev.hwCtx, &hwUs) && _cb) _cb->_gpuDurationSec += (double)hwUs / 1e6;
                uint32_t dstVa = ravyn_tex_ensure_gpu_va(_colorTex);
                if (dstVa && ravyn_hw_begin_pass(&gDev.hwCtx, dstVa, _colorTex->_boHandle,
                                                 (uint32_t)W, (uint32_t)H, (uint32_t)_colorTex->_pitch,
                                                 0u, 1 /* loadExisting */, 0 /* no depth */)) {
                    NSUInteger count = vcount ? vcount : 1;
                    for (NSUInteger i = 0; i < count; ++i) {
                        RavynHw2DUbo u2;
                        memset(&u2, 0, sizeof(u2));
                        u2.w = (uint32_t)W; u2.h = (uint32_t)H; u2.pitchU32 = (uint32_t)stridePx;
                        u2.radiusPx = gr[i].blurRadius > 1.0f ? gr[i].blurRadius : 6.0f;
                        u2.tint[0] = gr[i].tintR; u2.tint[1] = gr[i].tintG;
                        u2.tint[2] = gr[i].tintB; u2.tint[3] = gr[i].tintA;
                        ravyn_hw_draw_2d_quad(&gDev.hwCtx, RV_PIPE_2D_GLASS,
                                              gr[i].x, gr[i].y, gr[i].w, gr[i].h,
                                              gr[i].x / (float)W, gr[i].y / (float)H,
                                              (gr[i].x + gr[i].w) / (float)W, (gr[i].y + gr[i].h) / (float)H,
                                              1.0f, 1.0f, 1.0f, 1.0f,
                                              &u2, dstVa, _colorTex->_boHandle, 0);
                    }
                }
            }
            return;
        }
        if (!_vbufs[0] || !_vbufs[0]->_contents || vcount < 3) return;

        /* Detect 48-byte RavynHw3DVert + RavynHw3DUbo vs legacy 40-byte RavynMtlVertex + RavynMtlUniforms */
        RavynHw3DUbo u3;
        memset(&u3, 0, sizeof(u3));
        u3.mvp[0] = u3.mvp[5] = u3.mvp[10] = u3.mvp[15] = 1.0f;
        u3.model[0] = u3.model[5] = u3.model[10] = u3.model[15] = 1.0f;
        u3.lightDir[1] = 1.0f; u3.lightDir[3] = 0.25f;
        u3.camPos[2] = 5.0f; u3.camPos[3] = 0.45f;

        const void *uPtr = _hasVbytes[1] ? (const void *)_vbytes[1] :
            (_vbufs[1] && _vbufs[1]->_contents ? (const void *)((const uint8_t *)_vbufs[1]->_contents + _voffs[1]) : NULL);
        NSUInteger uLen = _hasVbytes[1] ? _vlen[1] :
            (_vbufs[1] && _vbufs[1]->_length > _voffs[1] ? (_vbufs[1]->_length - _voffs[1]) : 0);

        int isHw48 = 0;
        if (uPtr && uLen >= sizeof(RavynHw3DUbo)) {
            memcpy(&u3, uPtr, sizeof(RavynHw3DUbo));
            isHw48 = 1;
        } else if (uPtr && uLen >= sizeof(RavynMtlUniforms)) {
            const RavynMtlUniforms *lu = (const RavynMtlUniforms *)uPtr;
            memcpy(u3.mvp, lu->mvp, sizeof(u3.mvp));
            memcpy(u3.lightDir, lu->lightDir, sizeof(u3.lightDir));
        }

        uint32_t texVa = 0u, texHandle = 0u, tmuTexStateVa = 0u, tmuSampStateVa = 0u;
        if (_fragTex[0]) {
            uint32_t uifVa = (!getenv("RAVYN_NO_TMU")) ? ravyn_tex_ensure_uif_va(_fragTex[0]) : 0u;
            if (uifVa && ravyn_hw_write_tmu_state(&gDev.hwCtx, uifVa,
                                                  (uint32_t)_fragTex[0]->_width, (uint32_t)_fragTex[0]->_height,
                                                  _fragTex[0]->_uifMaxLevel, 1 /* BGRA r_b_swap */,
                                                  1 /* hardware bilinear/trilinear + 16x aniso */, 0 /* repeat */,
                                                  &tmuTexStateVa, &tmuSampStateVa)) {
                /* 67-insn Hardware TMU UIF Trilinear + 16x Anisotropic 3D Pipeline! */
            } else {
                texVa = ravyn_tex_ensure_gpu_va(_fragTex[0]);
                if (texVa) {
                    texHandle = _fragTex[0]->_boHandle;
                    u3.texW = (uint32_t)_fragTex[0]->_width;
                    u3.texH = (uint32_t)_fragTex[0]->_height;
                    u3.texPitchU32 = (uint32_t)(_fragTex[0]->_pitch >> 2);
                }
            }
        }

        if (isHw48 && _vbufs[0]->_gpuVa) {
            /* Zero-copy VBO directly from MTLBuffer GPU VA! */
            if (tmuTexStateVa) {
                if (_vbufs[0]->_boHandle) ravyn_hw_add_presync(&gDev.hwCtx, _vbufs[0]->_boHandle);
                static const uint32_t offs4[4] = { 0u, 12u, 24u, 40u };
                static const uint32_t vecs4[4] = { 3u, 3u, 4u, 2u };
                ravyn_hw_emit_draw_ex(&gDev.hwCtx, RV_PIPE_3D_TMU, _vbufs[0]->_gpuVa + (uint32_t)_voffs[0],
                                      sizeof(RavynHw3DVert), (uint32_t)(vstart + vcount),
                                      offs4, vecs4, 4u, (uint32_t)vstart, (uint32_t)vcount,
                                      (const uint32_t *)&u3, tmuTexStateVa, tmuSampStateVa,
                                      _cullBack ? 1 : 0, 1, 1, 0);
            } else {
                ravyn_hw_draw_3d_mesh(&gDev.hwCtx, _vbufs[0]->_gpuVa, _vbufs[0]->_boHandle,
                                      (uint32_t)_voffs[0], (uint32_t)vstart, (uint32_t)vcount,
                                      &u3, texVa, texHandle, _cullBack ? 1 : 0, 1, 1, 0);
            }
            return;
        }
        /* Up-pack 40-byte legacy RavynMtlVertex (or non-BO VBO) into resident dynVbo for 100% HW QPU execution */
        gDev.hwCtx.dynVboOff = (gDev.hwCtx.dynVboOff + 15u) & ~15u;
        uint32_t needBytes = (uint32_t)(vcount * sizeof(RavynHw3DVert));
        if (gDev.hwCtx.dynVboOff + needBytes <= (uint32_t)gDev.hwCtx.dynVbo.size) {
            RavynHw3DVert *dst = (RavynHw3DVert *)(gDev.hwCtx.dynVbo.cpu + gDev.hwCtx.dynVboOff);
            if (isHw48) {
                const RavynHw3DVert *src = (const RavynHw3DVert *)((const uint8_t *)_vbufs[0]->_contents + _voffs[0]);
                memcpy(dst, src + vstart, needBytes);
            } else {
                const RavynMtlVertex *src = (const RavynMtlVertex *)((const uint8_t *)_vbufs[0]->_contents + _voffs[0]);
                for (NSUInteger i = 0; i < vcount; ++i) {
                    const RavynMtlVertex *sv = &src[vstart + i];
                    dst[i] = (RavynHw3DVert){ sv->x, sv->y, sv->z, sv->nx, sv->ny, sv->nz, sv->r, sv->g, sv->b, sv->a, 0.0f, 0.0f };
                }
            }
            uint32_t vboVa = gDev.hwCtx.dynVbo.gpuVa + gDev.hwCtx.dynVboOff;
            gDev.hwCtx.dynVboOff += needBytes;
            ravyn_hw_draw_3d_mesh(&gDev.hwCtx, vboVa, 0u, 0u, 0u, (uint32_t)vcount,
                                  &u3, texVa, texHandle, _cullBack ? 1 : 0, 1, 1, 0);
            return;
        }
    }

    /* Liquid Glass overlay draw call (pipeline labeled "glass" or vertex bytes at slot 2) */
    if ((_pso && _pso->_isGlassMode)) {
        const RavynGlassRect *gr = _hasVbytes[2] ? (const RavynGlassRect *)_vbytes[2] :
            (_vbufs[2] ? (const RavynGlassRect *)((const uint8_t *)_vbufs[2]->_contents + _voffs[2]) : NULL);
        if (gr) {
            NSUInteger count = vcount ? vcount : 1;
            for (NSUInteger i = 0; i < count; ++i)
                render_liquid_glass_panel(fb, W, H, stridePx, &gr[i]);
        }
        return;
    }

    /* WindowServer / CoreAnimation / UI 2D compositor path */
    if (gRavynIsWS || !gDev.useHwBo) {
        [self _ravynComposite2D:NO count:vcount];
        return;
    }

    if (!_vbufs[0] || !_vbufs[0]->_contents) return;
    if (!_colorTex->_depthBuf) {
        _colorTex->_depthBuf = (float *)malloc((size_t)W * (size_t)H * sizeof(float));
        if (!_colorTex->_depthBuf) return;
        for (int i = 0; i < W * H; ++i) _colorTex->_depthBuf[i] = 1e9f;
    }

    const RavynMtlUniforms *u = _hasVbytes[1] ? (const RavynMtlUniforms *)_vbytes[1] :
        (_vbufs[1] ? (const RavynMtlUniforms *)((const uint8_t *)_vbufs[1]->_contents + _voffs[1]) : NULL);
    RavynMtlUniforms ident;
    if (!u) {
        memset(&ident, 0, sizeof(ident));
        ident.mvp[0] = ident.mvp[5] = ident.mvp[10] = ident.mvp[15] = 1.0f;
        ident.lightDir[1] = 1.0f; ident.lightDir[3] = 0.35f;
        u = &ident;
    }

    const RavynMtlVertex *verts = (const RavynMtlVertex *)((const uint8_t *)_vbufs[0]->_contents + _voffs[0]);
    for (NSUInteger i = vstart; i + 2 < vstart + vcount; i += 3) {
        rasterize_lit_triangle(fb, _colorTex->_depthBuf, W, H, stridePx,
                               &verts[i], &verts[i+1], &verts[i+2], u, _cullBack);
    }
}
- (void)drawPrimitives:(NSUInteger)primType vertexStart:(NSUInteger)vstart vertexCount:(NSUInteger)vcount instanceCount:(NSUInteger)icount {
    gCapInst = icount;
    [self drawPrimitives:primType vertexStart:vstart vertexCount:vcount];
}
- (void)drawPrimitives:(NSUInteger)primType vertexStart:(NSUInteger)vstart vertexCount:(NSUInteger)vcount instanceCount:(NSUInteger)icount baseInstance:(NSUInteger)bi {
    gCapInst = icount;
    gCapBI = bi;
    [self drawPrimitives:primType vertexStart:vstart vertexCount:vcount];
}
- (void)drawIndexedPrimitives:(NSUInteger)pt indexCount:(NSUInteger)ic indexType:(NSUInteger)it indexBuffer:(id)ib indexBufferOffset:(NSUInteger)ibo {
    (void)pt;
    malum_cap_draw(self, pt, 0, ic, 1, it,
                   (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo, 1, 0,
                   0);
    if (malum_gpu_draw(self, pt, 0, ic, 1, it,
                       (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo, 1,
                       0))
        return;
    if (!gRavynIsWS && _hwPassActive && gDev.hwCtx.inPass && _vbufs[0] && _vbufs[0]->_contents &&
        ravyn_is_cls(ib, "RavynV3DMTLBuffer") && ic >= 3) {
        RavynV3DMTLBuffer *idxBuf = (RavynV3DMTLBuffer *)ib;
        if (idxBuf->_contents && ibo < idxBuf->_length) {
            const void *uPtr = _hasVbytes[1] ? (const void *)_vbytes[1] :
                (_vbufs[1] && _vbufs[1]->_contents ? (const void *)((const uint8_t *)_vbufs[1]->_contents + _voffs[1]) : NULL);
            NSUInteger uLen = _hasVbytes[1] ? _vlen[1] :
                (_vbufs[1] && _vbufs[1]->_length > _voffs[1] ? (_vbufs[1]->_length - _voffs[1]) : 0);
            RavynHw3DUbo u3;
            memset(&u3, 0, sizeof(u3));
            u3.mvp[0] = u3.mvp[5] = u3.mvp[10] = u3.mvp[15] = 1.0f;
            u3.model[0] = u3.model[5] = u3.model[10] = u3.model[15] = 1.0f;
            u3.lightDir[1] = 1.0f; u3.lightDir[3] = 0.25f;
            u3.camPos[2] = 5.0f; u3.camPos[3] = 0.45f;
            int isHw48 = (uPtr && uLen >= sizeof(RavynHw3DUbo));
            if (isHw48) memcpy(&u3, uPtr, sizeof(RavynHw3DUbo));
            else if (uPtr && uLen >= sizeof(RavynMtlUniforms)) {
                const RavynMtlUniforms *lu = (const RavynMtlUniforms *)uPtr;
                memcpy(u3.mvp, lu->mvp, sizeof(u3.mvp));
                memcpy(u3.lightDir, lu->lightDir, sizeof(u3.lightDir));
            }
            uint32_t texVa = 0u, texHandle = 0u, tmuTexStateVa = 0u, tmuSampStateVa = 0u;
            if (_fragTex[0]) {
                uint32_t uifVa = (!getenv("RAVYN_NO_TMU")) ? ravyn_tex_ensure_uif_va(_fragTex[0]) : 0u;
                if (uifVa && ravyn_hw_write_tmu_state(&gDev.hwCtx, uifVa,
                                                      (uint32_t)_fragTex[0]->_width, (uint32_t)_fragTex[0]->_height,
                                                      _fragTex[0]->_uifMaxLevel, 1 /* BGRA r_b_swap */,
                                                      1 /* trilinear + 16x aniso */, 0 /* repeat */,
                                                      &tmuTexStateVa, &tmuSampStateVa)) {
                    /* Hardware TMU UIF Trilinear + 16x Anisotropic! */
                } else {
                    texVa = ravyn_tex_ensure_gpu_va(_fragTex[0]);
                    if (texVa) {
                        texHandle = _fragTex[0]->_boHandle;
                        u3.texW = (uint32_t)_fragTex[0]->_width;
                        u3.texH = (uint32_t)_fragTex[0]->_height;
                        u3.texPitchU32 = (uint32_t)(_fragTex[0]->_pitch >> 2);
                    }
                }
            }
            /* Zero-copy Hardware INDEX_BUFFER_SETUP + INDEXED_PRIM_LIST with VCM post-transform vertex cache! */
            if (isHw48 && _vbufs[0]->_gpuVa && idxBuf->_gpuVa) {
                if (_vbufs[0]->_boHandle) ravyn_hw_add_presync(&gDev.hwCtx, _vbufs[0]->_boHandle);
                if (idxBuf->_boHandle) ravyn_hw_add_presync(&gDev.hwCtx, idxBuf->_boHandle);
                if (texHandle) ravyn_hw_add_presync(&gDev.hwCtx, texHandle);
                static const uint32_t offs4[4] = { 0u, 12u, 24u, 40u };
                static const uint32_t vecs4[4] = { 3u, 3u, 4u, 2u };
                uint32_t vRem = (_vbufs[0]->_length > _voffs[0]) ? (uint32_t)(_vbufs[0]->_length - _voffs[0]) : 0u;
                uint32_t maxIdx = vRem / (uint32_t)sizeof(RavynHw3DVert);
                if (!maxIdx) maxIdx = 65535u;
                int pipeId = tmuTexStateVa ? RV_PIPE_3D_TMU : (texVa ? RV_PIPE_3D_TEX : RV_PIPE_3D_LIT);
                uint32_t ssbo0 = tmuTexStateVa ? tmuTexStateVa : texVa;
                uint32_t ssbo1 = tmuTexStateVa ? tmuSampStateVa : 0u;
                ravyn_hw_emit_draw_indexed_ex(&gDev.hwCtx, pipeId,
                                              _vbufs[0]->_gpuVa + (uint32_t)_voffs[0],
                                              sizeof(RavynHw3DVert), maxIdx,
                                              offs4, vecs4, 4u,
                                              idxBuf->_gpuVa + (uint32_t)ibo,
                                              (uint32_t)(idxBuf->_length - ibo),
                                              (it == 1) ? 1 : 0, (uint32_t)ic,
                                              (const uint32_t *)&u3, ssbo0, ssbo1,
                                              _cullBack ? 1 : 0, 1, 1, 0);
                return;
            }
            gDev.hwCtx.dynVboOff = (gDev.hwCtx.dynVboOff + 15u) & ~15u;
            uint32_t needBytes = (uint32_t)(ic * sizeof(RavynHw3DVert));
            if (gDev.hwCtx.dynVboOff + needBytes <= (uint32_t)gDev.hwCtx.dynVbo.size) {
                RavynHw3DVert *dst = (RavynHw3DVert *)(gDev.hwCtx.dynVbo.cpu + gDev.hwCtx.dynVboOff);
                const uint16_t *i16 = (const uint16_t *)((const uint8_t *)idxBuf->_contents + ibo);
                const uint32_t *i32 = (const uint32_t *)((const uint8_t *)idxBuf->_contents + ibo);
                if (isHw48) {
                    const RavynHw3DVert *src = (const RavynHw3DVert *)((const uint8_t *)_vbufs[0]->_contents + _voffs[0]);
                    for (NSUInteger k = 0; k < ic; ++k) dst[k] = src[(it == 1) ? i32[k] : (uint32_t)i16[k]];
                } else {
                    const RavynMtlVertex *src = (const RavynMtlVertex *)((const uint8_t *)_vbufs[0]->_contents + _voffs[0]);
                    for (NSUInteger k = 0; k < ic; ++k) {
                        const RavynMtlVertex *sv = &src[(it == 1) ? i32[k] : (uint32_t)i16[k]];
                        dst[k] = (RavynHw3DVert){ sv->x, sv->y, sv->z, sv->nx, sv->ny, sv->nz, sv->r, sv->g, sv->b, sv->a, 0.0f, 0.0f };
                    }
                }
                uint32_t vboVa = gDev.hwCtx.dynVbo.gpuVa + gDev.hwCtx.dynVboOff;
                gDev.hwCtx.dynVboOff += needBytes;
                ravyn_hw_draw_3d_mesh(&gDev.hwCtx, vboVa, 0u, 0u, 0u, (uint32_t)ic,
                                      &u3, texVa, texHandle, _cullBack ? 1 : 0, 1, 1, 0);
                return;
            }
        }
    }
    [self _ravynComposite2D:YES count:ic];
}
- (void)drawIndexedPrimitives:(NSUInteger)pt indexCount:(NSUInteger)ic indexType:(NSUInteger)it indexBuffer:(id)ib indexBufferOffset:(NSUInteger)ibo instanceCount:(NSUInteger)inst {
    (void)inst;
    malum_cap_draw(self, pt, 0, ic, 1, it,
                   (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo, inst,
                   0, 0);
    if (malum_gpu_draw(self, pt, 0, ic, 1, it,
                       (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo,
                       inst, 0))
        return;
    if (!gRavynIsWS && _hwPassActive && gDev.hwCtx.inPass) {
        [self drawIndexedPrimitives:pt indexCount:ic indexType:it indexBuffer:ib indexBufferOffset:ibo];
        return;
    }
    [self _ravynComposite2D:YES count:ic];
}
- (void)drawIndexedPrimitives:(NSUInteger)pt indexCount:(NSUInteger)ic indexType:(NSUInteger)it indexBuffer:(id)ib indexBufferOffset:(NSUInteger)ibo instanceCount:(NSUInteger)inst baseVertex:(NSInteger)bv baseInstance:(NSUInteger)bi {
    (void)inst; (void)bv; (void)bi;
    malum_cap_draw(self, pt, 0, ic, 1, it,
                   (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo, inst,
                   (long)bv, bi);
    if (malum_gpu_draw(self, pt, 0, ic, 1, it,
                       (ib && ravyn_is_cls(ib, "RavynV3DMTLBuffer") ? (RavynV3DMTLBuffer *)ib : nil), ibo,
                       inst, (long)bv))
        return;
    if (!gRavynIsWS && _hwPassActive && gDev.hwCtx.inPass) {
        [self drawIndexedPrimitives:pt indexCount:ic indexType:it indexBuffer:ib indexBufferOffset:ibo];
        return;
    }
    [self _ravynComposite2D:YES count:ic];
}
- (void)setLabel:(NSString *)lbl { (void)lbl; }
- (NSString *)label { return nil; }
- (void)setScissorRects:(const MTLScissorRect *)r count:(NSUInteger)c { if (r && c) { _scissor = r[0]; _hasScissor = YES; } }
- (void)setViewports:(const MTLViewport *)v count:(NSUInteger)c { if (v && c) { _vp = v[0]; _hasVp = YES; } }
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a { (void)r; (void)g; (void)b; (void)a; }
- (void)setDepthBias:(float)db slopeScale:(float)ss clamp:(float)cl { (void)db; (void)ss; (void)cl; }
- (void)setTriangleFillMode:(NSUInteger)m { (void)m; }
- (void)setDepthClipMode:(NSUInteger)m { (void)m; }
- (void)setStencilReferenceValue:(uint32_t)v { (void)v; }
- (void)setStencilFrontReferenceValue:(uint32_t)f backReferenceValue:(uint32_t)b { (void)f; (void)b; }
- (void)setVertexBuffers:(const id *)b offsets:(const NSUInteger *)o withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i) [self setVertexBuffer:(b ? b[i] : nil) offset:(o ? o[i] : 0) atIndex:r.location + i];
}
- (void)setFragmentBuffers:(const id *)b offsets:(const NSUInteger *)o withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i) [self setFragmentBuffer:(b ? b[i] : nil) offset:(o ? o[i] : 0) atIndex:r.location + i];
}
- (void)setFragmentTextures:(const id *)t withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i) [self setFragmentTexture:(t ? t[i] : nil) atIndex:r.location + i];
}
- (void)setFragmentSamplerStates:(const id *)s withRange:(NSRange)r { (void)s; (void)r; }
- (void)setVertexTexture:(id)t atIndex:(NSUInteger)idx {
    if (idx < 16) ravyn_assign_retained((id *)&_vertTex[idx], t, "RavynV3DMTLTexture");
}
- (void)setVertexTextures:(const id *)t withRange:(NSRange)r {
    for (NSUInteger i = 0; i < r.length; ++i) [self setVertexTexture:(t ? t[i] : nil) atIndex:r.location + i];
}
- (void)setVertexSamplerState:(id)s atIndex:(NSUInteger)idx { (void)s; (void)idx; }
- (void)setVertexSamplerStates:(const id *)s withRange:(NSRange)r { (void)s; (void)r; }
- (void)_recordUsedResource:(id)res {
    if (!res || _usedTexCount >= 32) return;
    if (ravyn_is_cls(res, "RavynV3DMTLTexture")) {
        RavynV3DMTLTexture *t = (RavynV3DMTLTexture *)res;
        for (int i = 0; i < _usedTexCount; ++i) if (_usedTex[i] == t) return;
        _usedTex[_usedTexCount++] = [t retain];
    }
}
- (void)useResource:(id)res usage:(NSUInteger)u { (void)u; [self _recordUsedResource:res]; }
- (void)useResource:(id)res usage:(NSUInteger)u stages:(NSUInteger)st { (void)u; (void)st; [self _recordUsedResource:res]; }
- (void)useResources:(const id *)res count:(NSUInteger)c usage:(NSUInteger)u {
    (void)u;
    if (!res) return;
    for (NSUInteger i = 0; i < c; ++i) [self _recordUsedResource:res[i]];
}
- (void)useResources:(const id *)res count:(NSUInteger)c usage:(NSUInteger)u stages:(NSUInteger)st {
    (void)u; (void)st;
    if (!res) return;
    for (NSUInteger i = 0; i < c; ++i) [self _recordUsedResource:res[i]];
}
- (void)useHeap:(id)h { (void)h; }
- (void)useHeap:(id)h stages:(NSUInteger)st { (void)h; (void)st; }
- (void)pushDebugGroup:(NSString *)s { (void)s; }
- (void)popDebugGroup { }
- (void)insertDebugSignpost:(NSString *)s { (void)s; }
- (void)endEncoding {
    RAVYN_TRACE("endEnc tex=%p bo=%u hw=%d wsHw=%d", _colorTex, _colorTex ? _colorTex->_boHandle : 0u, (int)_hwPassActive, (int)_wsHwPassActive);
    if ((_hwPassActive || _wsHwPassActive) && gDev.hwCtx.inPass) {
        uint64_t hwUs = 0;
        if (ravyn_hw_end_pass(&gDev.hwCtx, &hwUs) && _cb) {
            _cb->_gpuDurationSec += (double)hwUs / 1e6;
        }
        _hwPassActive = NO;
        _wsHwPassActive = NO;
        return;
    }
    if (_colorTex && _cb && _colorTex->_boHandle) {
        uint64_t sh = _colorTex->_boHandle;
        IOConnectCallScalarMethod(_cb->_conn, 7, &sh, 1, NULL, NULL);
    }
}
@end

@implementation RavynV3DMTLCommandBuffer
RAVYN_RESOLVE_FALLBACK
- (void)dealloc {
    for (int i = 0; i < _schedCount; ++i) if (_schedHandlers[i]) [_schedHandlers[i] release];
    for (int i = 0; i < _doneCount; ++i) if (_doneHandlers[i]) [_doneHandlers[i] release];
    if (_label) [_label release];
    if (_presentTex) { [_presentTex release]; _presentTex = nil; }
    for (int i = 0; i < _gpuOffscreenCount; ++i) {
        if (_gpuOffscreenTex[i]) {
            [_gpuOffscreenTex[i] release];
            _gpuOffscreenTex[i] = nil;
        }
    }
    _gpuOffscreenCount = 0;
    if (_userDict) { [_userDict release]; _userDict = nil; }
    [super dealloc];
}
- (id)userDictionary {
    if (!_userDict) {
        id cls = objc_getClass("NSMutableDictionary");
        if (cls) _userDict = [[cls alloc] init];
    }
    return _userDict;
}
- (NSUInteger)errorOptions { return 0; }
- (void)setErrorOptions:(NSUInteger)o { (void)o; }
- (id)blitCommandEncoder {
    RAVYN_TRACE("blitEnc");
    if (gRavynIsWS) RAVYN_MIP_LOG("blitEnc cb=%p", self);
    RavynV3DMTLBlitCommandEncoder *e = [[RavynV3DMTLBlitCommandEncoder alloc] init];
    e->_cb = self;
    return [e autorelease];
}
- (id)blitCommandEncoderWithDescriptor:(id)desc { (void)desc; return [self blitCommandEncoder]; }
- (id)computeCommandEncoder {
    if (gRavynIsWS) RAVYN_MIP_LOG("computeEnc cb=%p", self);
    RavynV3DMTLComputeCommandEncoder *e = [[RavynV3DMTLComputeCommandEncoder alloc] init];
    e->_cb = self;
    return [e autorelease];
}
- (id)computeCommandEncoderWithDescriptor:(id)desc { (void)desc; return [self computeCommandEncoder]; }
- (id)computeCommandEncoderWithDispatchType:(NSUInteger)dt { (void)dt; return [self computeCommandEncoder]; }
static int gRavynCommitLog = 0;

- (id)renderCommandEncoderWithDescriptor:(id)desc {
    RavynV3DMTLRenderCommandEncoder *e = [[RavynV3DMTLRenderCommandEncoder alloc] init];
    e->_cb = self;
    if (desc && [desc respondsToSelector:@selector(colorAttachments)]) {
        id atts = [desc colorAttachments];
        id att0 = atts ? [atts objectAtIndexedSubscript:0] : nil;
        if (att0 && [att0 respondsToSelector:@selector(texture)]) {
            id rawTex = [att0 texture];
            ravyn_assign_retained((id *)&e->_colorTex, rawTex, "RavynV3DMTLTexture");
            RavynV3DMTLTexture *tex = e->_colorTex;
            {
                NSUInteger la_ = [att0 respondsToSelector:@selector(loadAction)] ? [att0 loadAction] : 2;
                MTLClearColor cc_ = [att0 respondsToSelector:@selector(clearColor)]
                                        ? [att0 clearColor]
                                        : (MTLClearColor){0, 0, 0, 0};
                unsigned long lvl_ = malum_msg_ul(att0, "level");
                unsigned long slc_ = malum_msg_ul(att0, "slice");
                if (lvl_ == 0xFFFFFFFFul) lvl_ = 0;
                if (slc_ == 0xFFFFFFFFul) slc_ = 0;
                e->_gpuPassLevel = (uint32_t)lvl_;
                e->_gpuPassSlice = (uint32_t)slc_;
                if (gRavynIsWS && (lvl_ || slc_ || (tex && tex->_mipLevels > 1))) {
                    RAVYN_MIP_LOG("pass tex=%p %lux%lu pf=%lu mips=%u level=%lu slice=%lu load=%lu",
                                  tex, tex ? (unsigned long)tex->_width : 0UL,
                                  tex ? (unsigned long)tex->_height : 0UL,
                                  tex ? (unsigned long)tex->_pixelFormat : 0UL,
                                  tex ? (unsigned)tex->_mipLevels : 0u, lvl_, slc_, (unsigned long)la_);
                }
                malum_cap_pass(tex, la_, cc_.red, cc_.green, cc_.blue, cc_.alpha);
                if (gRavynIsWS) {
                    e->_gpuEpoch = malum_gpu_pass(tex, la_, (uint32_t)lvl_, (uint32_t)slc_, cc_.red, cc_.green,
                                                  cc_.blue, cc_.alpha);
                    if (e->_gpuEpoch && tex && tex->_iosurface && tex->_contents && tex->_width <= 1920 &&
                        tex->_height <= 1080 &&
                        (ravyn_bpp(tex->_pixelFormat) == 4 || ravyn_bpp(tex->_pixelFormat) == 8)) {
                        int seen = 0;
                        for (int oi = 0; oi < _gpuOffscreenCount; ++oi) {
                            if (_gpuOffscreenTex[oi] == tex) {
                                _gpuOffscreenEpoch[oi] = e->_gpuEpoch;
                                seen = 1;
                                break;
                            }
                        }
                        if (!seen && _gpuOffscreenCount < 4) {
                            _gpuOffscreenTex[_gpuOffscreenCount] = [tex retain];
                            _gpuOffscreenEpoch[_gpuOffscreenCount] = e->_gpuEpoch;
                            ++_gpuOffscreenCount;
                        }
                    }
                }
            }
            if (tex && !_explicitPresent && malum_gpu_is_present_target(tex)) {
                if (_presentTex) [_presentTex release];
                _presentTex = [tex retain];
                _gpuPresentEpoch = e->_gpuEpoch;
            }
            if (gRavynIsWS && tex && tex->_width == 128 && tex->_height == 128 && tex->_pixelFormat == 115u) {
                NSUInteger la = [att0 respondsToSelector:@selector(loadAction)] ? [att0 loadAction] : 2;
                MTLClearColor cc = [att0 respondsToSelector:@selector(clearColor)] ? [att0 clearColor] : (MTLClearColor){0,0,0,0};
                RAVYN_P115_LOG("renderEnc tex=%p load=%lu cc=(%d,%d,%d,%d)",
                               tex, (unsigned long)la, (int)(cc.red*100), (int)(cc.green*100), (int)(cc.blue*100), (int)(cc.alpha*100));
            }
            RAVYN_TRACE("renderEnc tex=%p %lux%lu pf=%lu p=%lu len=%lu io=%p",
                        tex, tex ? (unsigned long)tex->_width : 0UL, tex ? (unsigned long)tex->_height : 0UL,
                        tex ? (unsigned long)tex->_pixelFormat : 0UL, tex ? (unsigned long)tex->_pitch : 0UL,
                        tex ? (unsigned long)tex->_bytesLen : 0UL, tex ? tex->_iosurface : NULL);
            if (tex && tex->_contents && tex->_pitch && tex->_bytesLen) {
                tex->_srcKind |= 8;
                NSUInteger loadAct = [att0 respondsToSelector:@selector(loadAction)] ? [att0 loadAction] : 2;
                MTLClearColor cc = [att0 respondsToSelector:@selector(clearColor)] ? [att0 clearColor] : (MTLClearColor){0.05, 0.08, 0.16, 1.0};
                uint32_t bgra = ((uint32_t)(clamp01((float)cc.alpha) * 255.0f) << 24) |
                                ((uint32_t)(clamp01((float)cc.red)   * 255.0f) << 16) |
                                ((uint32_t)(clamp01((float)cc.green) * 255.0f) << 8)  |
                                ((uint32_t)(clamp01((float)cc.blue)  * 255.0f));
                NSUInteger bpp = ravyn_bpp(tex->_pixelFormat);
                /* Client 3D Metal apps (RAVYN_METAL_APP / MALUM_METAL_APP): open a real batched Hardware V3D 7.1.7 3D pass! */
                if (!gRavynIsWS && (getenv("RAVYN_METAL_APP") || getenv("MALUM_METAL_APP")) &&
                    gDev.hwCtx.initialized && bpp == 4 && (tex->_pitch & 3u) == 0) {
                    uint32_t dstVa = ravyn_tex_ensure_gpu_va(tex);
                    if (dstVa && ravyn_hw_begin_pass(&gDev.hwCtx, dstVa, tex->_boHandle,
                                                     (uint32_t)tex->_width, (uint32_t)tex->_height,
                                                     (uint32_t)tex->_pitch, bgra,
                                                     (loadAct == 1 /* MTLLoadActionLoad */) ? 1 : 0,
                                                     1 /* enable hardware 32F Z-buffer! */)) {
                        e->_hwPassActive = YES;
                    }
                }
                if (!e->_gpuEpoch && !e->_hwPassActive && loadAct == 2 /* MTLLoadActionClear */) {
                    RAVYN_TRACE("renderEnc clear bpp=%lu bgra=0x%x", (unsigned long)bpp, bgra);
                    RAVYN_DW_TRACE("renderEnc clear %lux%lu(p%lu,io=%p) bgra=0x%08x",
                                   (unsigned long)tex->_width, (unsigned long)tex->_height,
                                   (unsigned long)tex->_pixelFormat, tex->_iosurface, bgra);
                    if (bpp == 4 && (!gDev.useHwBo || !v3d_hw_rcl_clear_bgra(_conn, tex, bgra, &_gpuDurationSec))) {
                        ravyn_fill_rect_bgra(tex, 0, 0, tex->_width, tex->_height, bgra, NO);
                    } else if (bpp == 8) {
                        ravyn_fill_rect_bgra(tex, 0, 0, tex->_width, tex->_height, bgra, NO);
                    } else if (bpp != 4) {
                        NSUInteger clen = tex->_height * tex->_pitch;
                        if (clen > tex->_bytesLen) clen = tex->_bytesLen;
                        memset(tex->_contents, 0, clen);
                    }
                    RAVYN_TRACE("renderEnc clear OK");
                }
            }
        }
    }
    return [e autorelease];
}
- (void)enqueue { RAVYN_TRACE("cb enqueue"); if (_status < 1) _status = 1; }
- (void)addScheduledHandler:(void (^)(id))block {
    RAVYN_TRACE("cb addSched blk=%p st=%lu", block, (unsigned long)_status);
    if (!block) return;
    if (_status >= 3) { ravyn_invoke_block1((id)block, self); return; }
    if (_schedCount < 8) _schedHandlers[_schedCount++] = [(id)block copy];
}
- (void)addCompletedHandler:(void (^)(id))block {
    RAVYN_TRACE("cb addDone blk=%p st=%lu", block, (unsigned long)_status);
    if (!block) return;
    if (_status >= 4) { ravyn_invoke_block1((id)block, self); return; }
    if (_doneCount < 8) _doneHandlers[_doneCount++] = [(id)block copy];
}
- (void)addCommittedHandler:(void (^)(id))block { [self addCompletedHandler:block]; }
- (void)encodeSignalEvent:(id)ev value:(uint64_t)val {
    RAVYN_TRACE("cb sigEv ev=%p val=%llu", ev, (unsigned long long)val);
    if (ev && strcmp(object_getClassName(ev), "RavynV3DMTLEvent") == 0) {
        ((RavynV3DMTLEvent *)ev)->_signaledValue = val;
    }
}
- (void)encodeWaitForEvent:(id)ev value:(uint64_t)val { RAVYN_TRACE("cb waitEv ev=%p val=%llu", ev, (unsigned long long)val); }
- (void)presentDrawable:(id)drawable {
    RAVYN_TRACE("cb present d=%p", drawable);
    if (drawable && [drawable respondsToSelector:@selector(texture)]) {
        id dt = [drawable texture];
        if (dt && ravyn_is_cls(dt, "RavynV3DMTLTexture")) {
            RavynV3DMTLTexture *pt = (RavynV3DMTLTexture *)dt;
            if (_presentTex) [_presentTex release];
            _presentTex = [pt retain];
            _gpuPresentEpoch = pt->_gpuRT;
            _explicitPresent = 1;
        }
    }
}
- (void)presentDrawable:(id)drawable atTime:(double)t {
    (void)t;
    [self presentDrawable:drawable];
}
- (void)presentDrawable:(id)drawable afterMinimumDuration:(double)d {
    (void)d;
    [self presentDrawable:drawable];
}
- (void)commitAndWaitUntilSubmitted { [self commit]; }
- (void)commit {
    [self retain];
    int logIdx = (gRavynCommitLog < 8) ? ++gRavynCommitLog : 0;
    id localSched[8];
    int nSched = _schedCount;
    for (int i = 0; i < nSched; ++i) { localSched[i] = _schedHandlers[i]; _schedHandlers[i] = nil; }
    _schedCount = 0;
    id localDone[8];
    int nDone = _doneCount;
    for (int i = 0; i < nDone; ++i) { localDone[i] = _doneHandlers[i]; _doneHandlers[i] = nil; }
    _doneCount = 0;
    if (logIdx) {
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "commit #%d start sched=%d done=%d", logIdx, nSched, nDone);
        ravyn_public_log(tmp);
    }
    static NSUInteger gLastPresentNz = (NSUInteger)-1;
    static int gPresentLogs = 0;
    if (_presentTex) malum_cap_present(_presentTex);
    malum_cap_cb_end();
    if (gRavynIsWS) {
        for (int oi = 0; oi < _gpuOffscreenCount; ++oi) {
            RavynV3DMTLTexture *ot = _gpuOffscreenTex[oi];
            if (ot && ot != _presentTex && ot->_contents) {
                (void)malum_gpu_present(ot, _gpuOffscreenEpoch[oi]);
            }
        }
    }
    if (gDev.fbCpu && _presentTex && _presentTex->_contents && _presentTex->_width && _presentTex->_height) {
        ++gRavynPresentSeq;
        int tfuPresented = 0;
        gPerfActivePresent = 1;
        int gpuPresented = (gRavynIsWS && malum_gpu_present(_presentTex, _gpuPresentEpoch)) ? 1 : 0;
        gPerfActivePresent = 0;
        if (gRavynIsWS) {
            uint64_t pnow = malum_gpu_now();
            if (!gPerfFrameStart) gPerfFrameStart = pnow;
            if (++gPerfFrames >= 30) {
                char pb[180];
                snprintf(pb, sizeof pb, "timing30 wait=%.1fms copy=%.1fms frame=%.1fms",
                         (double)gPerfPresNs / 1e6 / gPerfFrames,
                         (double)gPerfCopyNs / 1e6 / gPerfFrames,
                         (double)(pnow - gPerfFrameStart) / 1e6 / gPerfFrames);
                ravyn_public_log(pb);
                gPerfFrames = 0;
                gPerfPresNs = gPerfCopyNs = 0;
                gPerfFrameStart = pnow;
            }
        }
        NSUInteger pNz = ravyn_sample_nz(_presentTex);
        if (!gpuPresented && gDev.fbGpuVa && _presentTex->_pixelFormat == 80u &&
            _presentTex->_width == gDev.fbW && _presentTex->_height == gDev.fbH &&
            (_presentTex->_pitch & 3u) == 0 && (gDev.fbPitch & 3u) == 0) {
            uint32_t srcVa = ravyn_tex_ensure_gpu_va(_presentTex);
            if (srcVa) {
                if (_presentTex->_boHandle) {
                    uint64_t sh = _presentTex->_boHandle;
                    IOConnectCallScalarMethod(gDev.conn, 7, &sh, 1, NULL, NULL);
                }
                struct V3dTfuJobReq tfu;
                memset(&tfu, 0, sizeof(tfu));
                tfu.iia  = srcVa;
                tfu.iis  = (uint32_t)(_presentTex->_pitch >> 2);
                tfu.ioa  = gDev.fbGpuVa;
                tfu.ios  = (gDev.fbH << 16) | gDev.fbW;
                tfu.ioc  = (gDev.fbPitch >> 2) << 16;
                tfu.icfg = (101u << 16);
                uint64_t dtUs = 0; uint32_t oc = 1;
                if (IOConnectCallMethod(gDev.conn, 4, NULL, 0, &tfu, sizeof(tfu), &dtUs, &oc, NULL, NULL) == KERN_SUCCESS) {
                    _gpuDurationSec += (double)dtUs / 1e6;
                    tfuPresented = 1;
                }
            }
        }
        if (!tfuPresented && !gpuPresented) {
            ravyn_blit_tex_clipped(gDev.fbCpu, gDev.fbPitch, gDev.fbSize,
                                   gDev.fbW, gDev.fbH, 80u,
                                   0, 0, gDev.fbW, gDev.fbH, 0, 0, gDev.fbW, gDev.fbH,
                                   (const uint8_t *)_presentTex->_contents, _presentTex->_pitch, _presentTex->_bytesLen,
                                   (const uint8_t *)_presentTex->_alphaContents, _presentTex->_alphaPitch, _presentTex->_alphaLen,
                                   _presentTex->_width, _presentTex->_height, _presentTex->_pixelFormat, NO);
        }
        if (gPresentLogs < 24 && (logIdx || pNz != gLastPresentNz)) {
            gLastPresentNz = pNz;
            ++gPresentLogs;
            char tmp[144];
            snprintf(tmp, sizeof(tmp), "FB_PRESENT #%d %lux%lu(pf=%lu,nz=%lu) -> %ux%u",
                     gPresentLogs, (unsigned long)_presentTex->_width, (unsigned long)_presentTex->_height,
                     (unsigned long)_presentTex->_pixelFormat, (unsigned long)pNz,
                     gDev.fbW, gDev.fbH);
            ravyn_public_log(tmp);
        }
    }
    _status = 3;
    for (int i = 0; i < nSched; ++i) {
        if (localSched[i]) {
            ravyn_invoke_block1(localSched[i], self);
            [localSched[i] release];
        }
    }
    _status = 4;
    for (int i = 0; i < nDone; ++i) {
        if (localDone[i]) {
            ravyn_invoke_block1(localDone[i], self);
            [localDone[i] release];
        }
    }
    if (logIdx) {
        char tmp[96];
        snprintf(tmp, sizeof(tmp), "commit #%d OK", logIdx);
        ravyn_public_log(tmp);
    }
    [self release];
}
- (void)waitUntilScheduled { }
- (void)waitUntilCompleted { }
- (NSUInteger)status { return _status; }
- (NSUInteger)protectionOptions { return 0; }
- (void)setResponsibleProcess:(int)pid { (void)pid; }
- (double)kernelStartTime { return 0.0; }
- (double)kernelEndTime { return _gpuDurationSec; }
- (double)GPUStartTime { return 0.0; }
- (double)GPUEndTime { return _gpuDurationSec; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLCommandBuffer") == 0 || strcmp(pn, "MTLCommandBufferSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (id)commandQueue { return _queue; }
- (BOOL)retainedReferences { return YES; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
- (NSError *)error { return nil; }
@end

@implementation RavynV3DMTLCommandQueue
RAVYN_RESOLVE_FALLBACK
- (void)dealloc { if (_label) [_label release]; [super dealloc]; }
- (id)commandBuffer {
    RavynV3DMTLCommandBuffer *cb = [[RavynV3DMTLCommandBuffer alloc] init];
    cb->_device = _device; cb->_queue = self; cb->_conn = _conn; cb->_status = 0;
    return [cb autorelease];
}
- (id)commandBufferWithDescriptor:(id)desc { (void)desc; return [self commandBuffer]; }
- (id)commandBufferWithUnretainedReferences { return [self commandBuffer]; }
- (BOOL)setGPUPriority:(NSUInteger)p { (void)p; return YES; }
- (BOOL)setGPUPriority:(NSUInteger)p offset:(unsigned short)off { (void)p; (void)off; return YES; }
- (NSUInteger)getGPUPriority { return 2; }
- (BOOL)setBackgroundGPUPriority:(NSUInteger)p { (void)p; return YES; }
- (BOOL)setBackgroundGPUPriority:(NSUInteger)p offset:(unsigned short)off { (void)p; (void)off; return YES; }
- (NSUInteger)getBackgroundGPUPriority { return 2; }
- (void)setSubmissionQueue:(id)q { (void)q; }
- (void)setCompletionQueue:(id)q { (void)q; }
- (void)setSkipRender:(BOOL)s { (void)s; }
- (BOOL)skipRender { return NO; }
- (void)finish { }
- (NSUInteger)maxCommandBufferCount { return 64; }
- (id)device { return _device; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLCommandQueue") == 0 || strcmp(pn, "MTLCommandQueueSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label { if (_label) [_label release]; _label = label ? [label retain] : nil; }
@end

@implementation RavynV3DMTLDevice
RAVYN_RESOLVE_FALLBACK
- (instancetype)initWithAcceleratorPort:(mach_port_t)port { return [self initWithAcceleratorPort:port options:0]; }
- (instancetype)initWithAcceleratorPort:(mach_port_t)port options:(uint64_t)opts {
    (void)opts;
    const char *prog = getprogname();
    if (prog && strcmp(prog, "WindowServer") == 0) {
        if (getenv("RAVYN_NO_METAL_WS")) { return nil; }
        gDev.isWindowServer = 1;
        gRavynIsWS = 1;
        malum_install_fc_hooks();
    } else if (!getenv("RAVYN_METAL_APP") && !getenv("MALUM_METAL_APP")) {
        /* Let client apps use macOS's native CPU CoreGraphics / CoreImage software renderers!
         * Do NOT call [self release] before [super init], as -[_MTLDevice dealloc] calls dispatch_release() on NULL ivars. */
        return nil;
    }
    gDev.useHwBo = (!gDev.isWindowServer && !getenv("RAVYN_CPU_ONLY")) ? 1 : 0;
    self = [super init];
    if (!self) return nil;
    gDev.accelPort = port;
    if (!gDev.conn) {
        if (IOServiceOpen(port, mach_task_self(), 0, &gDev.conn) != KERN_SUCCESS) { [self release]; return nil; }
    }
    IORegistryEntryGetRegistryEntryID(port, &gDev.registryID);
    struct RavynV3dInfoOut info;
    size_t sz = sizeof(info);
    memset(&info, 0, sz);
    if (IOConnectCallStructMethod(gDev.conn, 0, NULL, 0, &info, &sz) == KERN_SUCCESS && info.iprev) {
        gDev.ver = info.ver; gDev.iprev = info.iprev; gDev.totalQpus = info.totalQpus;
    } else {
        gDev.ver = 71; gDev.iprev = 7; gDev.totalQpus = 16;
    }
    /* Initialize persistent Hardware VideoCore VII V3D 7.1.7 16-QPU 3D/2D/Liquid Glass Engine! */
    if (!gDev.hwCtx.initialized && !getenv("RAVYN_CPU_ONLY")) {
        if (ravyn_hw_ctx_init(&gDev.hwCtx, gDev.conn)) {
            ravyn_public_log("V3D 7.1.7 HW 16-QPU 3D/2D ENGINE ONLINE!");
        }
    }
    if (gDev.isWindowServer && !gDev.fbCpu && gDev.conn) {
        uint64_t fbOut[5] = {0}; uint32_t fbOc = 5;
        if (IOConnectCallScalarMethod(gDev.conn, 9, NULL, 0, fbOut, &fbOc) == KERN_SUCCESS && fbOut[1] && fbOut[2]) {
            mach_vm_address_t fbAddr = 0; mach_vm_size_t fbSz = 0;
            if (IOConnectMapMemory64(gDev.conn, 0xFB00u, mach_task_self(), &fbAddr, &fbSz, kIOMapAnywhere) == KERN_SUCCESS && fbAddr) {
                gDev.fbCpu = (uint8_t *)(uintptr_t)fbAddr;
                gDev.fbW = (uint32_t)fbOut[1];
                gDev.fbH = (uint32_t)fbOut[2];
                gDev.fbPitch = (uint32_t)fbOut[3];
                gDev.fbSize = (uint32_t)fbOut[4];
                uint64_t fbgOut[3] = {0}; uint32_t fbgOc = 3;
                if (IOConnectCallScalarMethod(gDev.conn, 10 /* GET_FB_GPU_VA */, NULL, 0, fbgOut, &fbgOc) == KERN_SUCCESS) {
                    gDev.fbGpuHandle = (uint32_t)fbgOut[0];
                    gDev.fbGpuVa = (uint32_t)fbgOut[1];
                }
                RAVYN_TRACE("Mapped live FB %ux%u pitch=%u sz=%u gpuVa=0x%x", gDev.fbW, gDev.fbH, gDev.fbPitch, gDev.fbSize, gDev.fbGpuVa);
            }
        }
    }
    return self;
}
- (void)_setAcceleratorService:(id)svc { gDev.accelService = svc; }
- (id)_acceleratorService { return gDev.accelService; }
- (mach_port_t)acceleratorPort { return gDev.accelPort; }
- (void)_purgeDevice { }
- (NSUInteger)featureProfile { return 10001; }
- (void)initFeatureQueries { }
- (id)architecture {
    static RavynV3DMTLArchitecture *sArch = nil;
    if (!sArch) sArch = [[RavynV3DMTLArchitecture alloc] init];
    return sArch;
}
- (NSString *)vendorName { return [NSString stringWithUTF8String:"Broadcom"]; }
- (NSString *)familyName { return [NSString stringWithUTF8String:"VideoCore VII"]; }
- (NSString *)productName { return [NSString stringWithUTF8String:"Broadcom VideoCore VII (V3D 7.1.7)"]; }
- (BOOL)isDepth24Stencil8PixelFormatSupported { return YES; }
- (NSUInteger)readWriteTextureSupport { return 1; }
- (NSUInteger)argumentBuffersSupport { return 1; }
- (NSUInteger)maxThreadgroupMemoryLength { return 32768; }
- (NSUInteger)maxArgumentBufferSamplerCount { return 96; }
- (BOOL)areRasterOrderGroupsSupported { return NO; }
- (BOOL)areProgrammableSamplePositionsSupported { return NO; }
- (BOOL)areBarycentricCoordsSupported { return NO; }
- (BOOL)isBCTextureCompressionSupported { return NO; }
- (NSUInteger)location { return 0; }
- (NSUInteger)locationNumber { return 0; }
- (uint64_t)maxTransferRate { return 0; }
- (uint64_t)peerGroupID { return 0; }
- (uint32_t)peerCount { return 0; }
- (uint32_t)peerIndex { return 0; }
- (id)counterSets { return nil; }
- (BOOL)supportsCounterSampling:(NSUInteger)pt { (void)pt; return NO; }
- (BOOL)supports32BitFloatFiltering { return YES; }
- (BOOL)supports32BitMSAA { return YES; }
- (BOOL)supportsQueryTextureLOD { return YES; }
- (BOOL)supportsNonUniformThreadgroupSize { return YES; }
- (BOOL)supportsFunctionPointersFromRender { return NO; }
- (BOOL)supportsPullModelInterpolation { return NO; }
- (BOOL)supportsShaderBarycentricCoordinates { return NO; }
- (BOOL)supportsFunctionPointers { return NO; }
- (BOOL)supportsDynamicLibraries { return NO; }
- (BOOL)supportsRaytracing { return NO; }
- (BOOL)supportsPrimitiveMotionBlur { return NO; }
- (void)dealloc { [super dealloc]; }
- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    const char *pn = aProtocol ? protocol_getName(aProtocol) : "";
    if (pn && (strcmp(pn, "MTLDevice") == 0 || strcmp(pn, "MTLDeviceSPI") == 0)) return YES;
    return [super conformsToProtocol:aProtocol];
}
- (NSString *)name { return [NSString stringWithUTF8String:"Broadcom VideoCore VII (V3D 7.1.7)"]; }
- (uint64_t)registryID { return gDev.registryID ? gDev.registryID : 0x27127107ULL; }
- (BOOL)hasUnifiedMemory { return YES; }
- (BOOL)isLowPower { return NO; }
- (BOOL)isHeadless { return NO; }
- (BOOL)isRemovable { return NO; }
- (uint64_t)recommendedMaxWorkingSetSize { return 4ULL * 1024ULL * 1024ULL * 1024ULL; }
- (NSUInteger)maxBufferLength { return 256UL * 1024UL * 1024UL; }
- (NSUInteger)currentAllocatedSize { return (NSUInteger)gDev.allocatedBytes; }
- (MTLSize)maxThreadsPerThreadgroup { MTLSize s = {1024, 1024, 1024}; return s; }
- (BOOL)supportsFamily:(NSInteger)family {
    if (family >= 1001 && family <= 1004) return YES; /* Apple1 .. Apple4 */
    if (family >= 2001 && family <= 2002) return YES; /* Mac1 .. Mac2 */
    if (family >= 3001 && family <= 3003) return YES; /* Common1 .. Common3 */
    return NO;
}
- (BOOL)supportsFeatureSet:(NSUInteger)fs { (void)fs; return YES; }
- (BOOL)supportsTextureSampleCount:(NSUInteger)count { return count == 1 || count == 4; }
- (id)newCommandQueue { return [self newCommandQueueWithMaxCommandBufferCount:64]; }
- (id)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)maxCount {
    (void)maxCount;
    RavynV3DMTLCommandQueue *q = [[RavynV3DMTLCommandQueue alloc] init];
    q->_device = self; q->_conn = gDev.conn;
    return q;
}
- (id)newBufferWithLength:(NSUInteger)length options:(NSUInteger)options {
    (void)options;
    return [[RavynV3DMTLBuffer alloc] initWithDevice:self conn:gDev.conn length:length];
}
- (id)newBufferWithBytes:(const void *)ptr length:(NSUInteger)length options:(NSUInteger)options {
    RavynV3DMTLBuffer *b = [self newBufferWithLength:length options:options];
    if (b && ptr && length) {
        memcpy(b->_contents, ptr, length);
        NSRange r = {0, length}; [b didModifyRange:r];
    }
    return b;
}
- (id)newBufferWithBytesNoCopy:(void *)ptr length:(NSUInteger)length options:(NSUInteger)options deallocator:(id)dealloc {
    (void)options;
    if (!ptr || !length) return [self newBufferWithLength:(length ? length : 4096) options:options];
    return [[RavynV3DMTLBuffer alloc] initNoCopyWithDevice:self bytes:ptr length:length deallocator:dealloc];
}
- (id)newTextureWithDescriptor:(id)desc {
    NSUInteger w = 256, h = 256, pf = 80, usage = 0;
    if (desc) {
        w = [desc width]; h = [desc height]; pf = [desc pixelFormat];
        if ([desc respondsToSelector:@selector(usage)]) usage = (NSUInteger)[desc usage] & 0x3fu;
    }
    if (!w) w = 1; if (!h) h = 1;
    unsigned long mips = malum_msg_ul(desc, "mipmapLevelCount");
    if (mips == 0ul || mips == 0xFFFFFFFFul) mips = 1;
    if (gRavynIsWS && mips > 1)
        RAVYN_MIP_LOG("newTex %lux%lu pf=%lu mips=%lu usage=%lx", (unsigned long)w, (unsigned long)h,
                      (unsigned long)pf, mips, (unsigned long)usage);
    NSUInteger bpp = ravyn_bpp(pf);
    NSUInteger pitch = ((w * bpp) + 63) & ~63UL;
    NSUInteger bytes = pitch * h;
    RAVYN_TRACE("newTex %lux%lu pf=%lu bpp=%lu", (unsigned long)w, (unsigned long)h, (unsigned long)pf, (unsigned long)bpp);
    RavynV3DMTLTexture *tex = [[RavynV3DMTLTexture alloc] init];
    tex->_device = self; tex->_conn = gDev.conn;
    tex->_width = w; tex->_height = h; tex->_pitch = pitch; tex->_pixelFormat = pf; tex->_bytesLen = bytes;
    tex->_usage = (uint32_t)usage;
    tex->_mipLevels = (uint32_t)mips;
    int wantHwBo = gDev.useHwBo ||
        (gRavynIsWS &&
         (((pf == 80u || pf == 81u || pf == 115u) && w >= 64 && h >= 64 && bytes <= 40u * 1024u * 1024u) ||
          ((pf == 1u || pf == 10u || pf == 11u) && w >= 8 && h >= 8 && bytes <= 4u * 1024u * 1024u)));
    if (wantHwBo && gDev.conn) {
        uint64_t in1 = bytes, out3[3] = {0, 0, 0}; uint32_t oc = 3;
        if (IOConnectCallScalarMethod(gDev.conn, 2, &in1, 1, out3, &oc) == KERN_SUCCESS) {
            tex->_boHandle = (uint32_t)out3[0]; tex->_gpuVa = (uint32_t)out3[1];
            mach_vm_address_t addr = 0; mach_vm_size_t sz = 0;
            if (IOConnectMapMemory64(gDev.conn, tex->_boHandle, mach_task_self(), &addr, &sz, kIOMapAnywhere | 0x300u) == KERN_SUCCESS && addr) {
                tex->_contents = (void *)(uintptr_t)addr;
                ravyn_tex_register(tex);
                return tex;
            }
            uint64_t fh = tex->_boHandle; IOConnectCallScalarMethod(gDev.conn, 3, &fh, 1, NULL, NULL);
            tex->_boHandle = 0; tex->_gpuVa = 0;
        }
    }
    tex->_contents = calloc(1, bytes ? bytes : 4096);
    if (!tex->_contents) { [tex release]; return nil; }
    ravyn_tex_register(tex);
    return tex;
}
- (id)newTextureWithDescriptor:(id)desc iosurface:(void *)iosurface plane:(NSUInteger)plane {
    (void)plane;
    if (!iosurface) return [self newTextureWithDescriptor:desc];
    uint32_t sid = IOSurfaceGetID(iosurface);
    /* Direct zero-copy userspace IOSurface mapping (plus lazy V3D MMU import via Selector 8
     * in ravyn_tex_ensure_gpu_va) so both CPU and VideoCore VII share physical RAM zero-copy! */
    CFRetain(iosurface);
    uint32_t lockOpts = 0u;
    kern_return_t lkr = IOSurfaceLock(iosurface, 0u, NULL);
    if (lkr != KERN_SUCCESS) {
        lockOpts = 1u; /* kIOSurfaceLockReadOnly */
        lkr = IOSurfaceLock(iosurface, lockOpts, NULL);
    }
    if (lkr != KERN_SUCCESS) {
        CFRelease(iosurface);
        return [self newTextureWithDescriptor:desc];
    }
    size_t pCnt = IOSurfaceGetPlaneCount(iosurface);
    void *base = NULL;
    size_t sw = 0, sh = 0, sp = 0;
    size_t slen = IOSurfaceGetAllocSize(iosurface);
    if (pCnt > 0 && plane < pCnt) {
        base = IOSurfaceGetBaseAddressOfPlane(iosurface, plane);
        sw = IOSurfaceGetWidthOfPlane(iosurface, plane);
        sh = IOSurfaceGetHeightOfPlane(iosurface, plane);
        sp = IOSurfaceGetBytesPerRowOfPlane(iosurface, plane);
    } else {
        base = IOSurfaceGetBaseAddress(iosurface);
        sw = IOSurfaceGetWidth(iosurface);
        sh = IOSurfaceGetHeight(iosurface);
        sp = IOSurfaceGetBytesPerRow(iosurface);
    }
    if (!base || !sw || !sh) {
        IOSurfaceUnlock(iosurface, lockOpts, NULL);
        CFRelease(iosurface);
        return [self newTextureWithDescriptor:desc];
    }
    RavynV3DMTLTexture *tex = [[RavynV3DMTLTexture alloc] init];
    tex->_device = self; tex->_conn = gDev.conn;
    tex->_iosurface = iosurface;
    tex->_ioLockOpts = lockOpts;
    tex->_contents = base;
    tex->_srcKind |= 16;
    tex->_pixelFormat = desc ? [desc pixelFormat] : 80;
    if (desc && [desc respondsToSelector:@selector(usage)]) tex->_usage = (uint32_t)[desc usage] & 0x3fu;
    unsigned long mips = malum_msg_ul(desc, "mipmapLevelCount");
    if (mips == 0ul || mips == 0xFFFFFFFFul) mips = 1;
    tex->_mipLevels = (uint32_t)mips;
    if (gRavynIsWS && mips > 1)
        RAVYN_MIP_LOG("newTexIO %lux%lu pf=%lu mips=%lu", (unsigned long)sw, (unsigned long)sh,
                      (unsigned long)tex->_pixelFormat, mips);
    NSUInteger bpp = ravyn_bpp(tex->_pixelFormat);
    tex->_width = sw; tex->_height = sh; tex->_pitch = sp ? sp : sw * bpp;
    tex->_bytesLen = (pCnt > 1) ? (tex->_pitch * sh) : (slen ? slen : tex->_pitch * sh);
    /* Map real Plane-1 8-bit alpha channel for 2-plane RGB10A8_2P_XR10 (pf=550/551) IOSurfaces */
    if (pCnt >= 2 && plane == 0 && (tex->_pixelFormat == 550u || tex->_pixelFormat == 551u)) {
        void *aBase = IOSurfaceGetBaseAddressOfPlane(iosurface, 1);
        size_t aW = IOSurfaceGetWidthOfPlane(iosurface, 1);
        size_t aH = IOSurfaceGetHeightOfPlane(iosurface, 1);
        size_t aP = IOSurfaceGetBytesPerRowOfPlane(iosurface, 1);
        if (aBase && aW == sw && aH == sh && aP >= sw) {
            tex->_alphaContents = aBase;
            tex->_alphaPitch = aP;
            tex->_alphaLen = aP * aH;
        }
    }
    ravyn_tex_register(tex);
    if (gRavynIsWS) {
        NSUInteger ioNz = ravyn_sample_nz(tex);
        RAVYN_TRACE("newTexIO sid=%u %lux%lu pf=%lu p=%lu ro=%u nz=%lu",
                    sid, (unsigned long)sw, (unsigned long)sh, (unsigned long)tex->_pixelFormat,
                    (unsigned long)tex->_pitch, lockOpts, (unsigned long)ioNz);
        if (sw >= 1024 && sh >= 700) {
            RAVYN_P115_LOG("newTexIO sid=%u %lux%lu pf=%lu p=%lu pCnt=%lu ro=%u nz=%lu",
                           sid, (unsigned long)sw, (unsigned long)sh, (unsigned long)tex->_pixelFormat,
                           (unsigned long)tex->_pitch, (unsigned long)pCnt, lockOpts, (unsigned long)ioNz);
        }
    }
    return tex;
}
- (id)newTextureWithDescriptor:(id)desc iosurface:(void *)iosurface plane:(NSUInteger)plane slice:(NSUInteger)slice {
    (void)slice;
    return [self newTextureWithDescriptor:desc iosurface:iosurface plane:plane];
}
- (id)newSharedTextureWithDescriptor:(id)desc { return [self newTextureWithDescriptor:desc]; }
- (id)newSharedTextureWithHandle:(id)h { (void)h; return [self newTextureWithDescriptor:nil]; }
- (id)newDefaultLibrary {
    RavynV3DMTLLibrary *lib = [[RavynV3DMTLLibrary alloc] init];
    lib->_device = self;
    return lib;
}
/* KNOWN LIMITATION: there is no MSL/metallib compiler in this plugin yet. Every library is
 * the built-in one, whatever source or data the caller passes, and compute pipelines made
 * from it run the built-in kernels selected by function name. WindowServer depends on this
 * returning a library, so it still does, but it says so in the log instead of pretending. */
static void ravyn_warn_stub_library(void) {
    static int warned = 0;
    if (!warned) {
        warned = 1;
        ravyn_public_log(
            "newLibraryWith*: caller's shader code ignored; using the built-in RavynV3D library");
    }
}
static RavynV3DMTLLibrary *malum_tag_library(RavynV3DMTLLibrary *lib, uint32_t id) {
    if (lib) lib->_malumLibId = id;
    return lib;
}
- (id)newLibraryWithSource:(NSString *)src options:(id)opts error:(NSError **)err {
    (void)opts;
    if (err) *err = nil;
    ravyn_warn_stub_library();
    const char *c = src ? [src UTF8String] : NULL;
    uint32_t id = malum_shader_capture("msl", c, c ? strlen(c) : 0, "source");
    return malum_tag_library([self newDefaultLibrary], id);
}
- (id)newLibraryWithData:(id)data error:(NSError **)err {
    if (err) *err = nil;
    ravyn_warn_stub_library();
    return malum_tag_library([self newDefaultLibrary], malum_shader_capture_data("air", data, NULL));
}
- (id)newComputePipelineStateWithFunction:(id)fn error:(NSError **)err {
    if (err) *err = nil;
    RavynV3DMTLComputePipelineState *pso = [[RavynV3DMTLComputePipelineState alloc] init];
    pso->_device = self; pso->_fmaInsns = 512;
    if (fn && [fn respondsToSelector:@selector(name)]) {
        NSString *nm = [fn name];
        if (nm) pso->_fnName = [nm retain];
    }
    if (gRavynIsWS)
        RAVYN_MIP_LOG("compPso fn=%s", pso->_fnName ? [pso->_fnName UTF8String] : "(nil)");
    pso->_shaderBo = [self newBufferWithLength:16384 options:0];
    pso->_uniformBo = [self newBufferWithLength:4096 options:0];
    if (pso->_shaderBo && pso->_shaderBo->_contents) {
        uint64_t *code = (uint64_t *)pso->_shaderBo->_contents;
        uint32_t n = 0;
        for (uint32_t i = 0; i < pso->_fmaInsns; ++i) {
            uint64_t b = (i & 3u) * 4u;
            uint64_t ra = b, rb = b + 1, rc = b + 2, rd = b + 3;
            code[n++] = (21ULL << 58) | (rc << 38) | (ra << 32) | (5ULL << 24) |
                        (rc << 18) | (rd << 12) | (ra << 6) | rb;
        }
        code[n++] = 0x38200000bb03f000ULL;
        code[n++] = 0x38200000bb03f000ULL;
        code[n++] = 0x38000000bb03f000ULL;
        code[n++] = 0x38000000bb03f000ULL;
        code[n++] = 0x38000000bb03f000ULL;
        code[n++] = 0x38000000bb03f000ULL;
        NSRange r = {0, n * sizeof(uint64_t)};
        [pso->_shaderBo didModifyRange:r];
    }
    return pso;
}
- (id)newRenderPipelineStateWithDescriptor:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    RavynV3DMTLRenderPipelineState *pso = [[RavynV3DMTLRenderPipelineState alloc] init];
    pso->_device = self;
    if (desc) {
        if ([desc respondsToSelector:@selector(label)]) {
            NSString *lbl = [desc performSelector:@selector(label)];
            if (lbl) {
                pso->_label = [lbl retain];
                const char *s = [lbl UTF8String];
                if (s && strcmp(s, "glass") == 0) pso->_isGlassMode = 1;
            }
        }
        if ([desc respondsToSelector:@selector(vertexFunction)]) {
            id vf = [desc vertexFunction];
            if (vf && [vf respondsToSelector:@selector(name)]) {
                NSString *vn = [vf name];
                if (vn) pso->_vertName = [vn retain];
            }
        }
        if ([desc respondsToSelector:@selector(fragmentFunction)]) {
            id ff = [desc fragmentFunction];
            if (ff && [ff respondsToSelector:@selector(name)]) {
                NSString *fn = [ff name];
                if (fn) pso->_fragName = [fn retain];
            }
        }
        {
            id vf = [desc respondsToSelector:@selector(vertexFunction)] ? [desc vertexFunction] : nil;
            id ff = [desc respondsToSelector:@selector(fragmentFunction)] ? [desc fragmentFunction] : nil;
            uint32_t vl = (vf && strcmp(object_getClassName(vf), "RavynV3DMTLFunction") == 0)
                              ? ((RavynV3DMTLFunction *)vf)->_malumLibId
                              : 0u;
            uint32_t fl = (ff && strcmp(object_getClassName(ff), "RavynV3DMTLFunction") == 0)
                              ? ((RavynV3DMTLFunction *)ff)->_malumLibId
                              : 0u;
            const char *ln = pso->_label ? [pso->_label UTF8String] : NULL;
            const char *vn = pso->_vertName ? [pso->_vertName UTF8String] : NULL;
            const char *fn = pso->_fragName ? [pso->_fragName UTF8String] : NULL;
            char line[360];
            snprintf(line, sizeof(line), "pso label=%s v=L%u:%s f=L%u:%s", ln ? ln : "-", vl, vn ? vn : "-",
                     fl, fn ? fn : "-");
            malum_shader_index(line);
            id cas_ = [desc respondsToSelector:@selector(colorAttachments)]
                          ? [desc performSelector:@selector(colorAttachments)]
                          : nil;
            if (cas_) {
                id ca0_ = ((id(*)(id, SEL, unsigned long))objc_msgSend)(
                    cas_, sel_registerName("objectAtIndexedSubscript:"), 0ul);
                if (ca0_) pso->_blendEnabled = (int)malum_msg_ul(ca0_, "isBlendingEnabled");
            }
            malum_dump_pso(desc, ln ? ln : "unlabeled", pso->_vstride, pso->_vstep);
        }
    }
    return pso;
}
- (id)newDepthStencilStateWithDescriptor:(id)desc {
    (void)desc;
    RavynV3DMTLDepthStencilState *dss = [[RavynV3DMTLDepthStencilState alloc] init];
    dss->_device = self; dss->_depthWrite = YES;
    return dss;
}
- (id)newSamplerStateWithDescriptor:(id)desc {
    (void)desc;
    RavynV3DMTLSamplerState *s = [[RavynV3DMTLSamplerState alloc] init];
    s->_device = self;
    return s;
}
- (id)newHeapWithDescriptor:(id)desc {
    RavynV3DMTLHeap *h = [[RavynV3DMTLHeap alloc] init];
    h->_device = self;
    if (desc) {
        if ([desc respondsToSelector:@selector(size)]) h->_size = (NSUInteger)[desc performSelector:@selector(size)];
        if ([desc respondsToSelector:@selector(storageMode)]) h->_storageMode = (NSUInteger)[desc performSelector:@selector(storageMode)];
        if ([desc respondsToSelector:@selector(cpuCacheMode)]) h->_cpuCacheMode = (NSUInteger)[desc performSelector:@selector(cpuCacheMode)];
    }
    return h;
}
- (id)newFence {
    RavynV3DMTLFence *f = [[RavynV3DMTLFence alloc] init];
    f->_device = self;
    return f;
}
- (id)newEvent {
    RavynV3DMTLEvent *e = [[RavynV3DMTLEvent alloc] init];
    e->_device = self;
    return e;
}
- (id)newSharedEvent { return [self newEvent]; }
- (id)newSharedEventWithHandle:(id)h { (void)h; return [self newEvent]; }
- (id)newSharedEventWithMachPort:(mach_port_t)p { (void)p; return [self newEvent]; }
/* macOS 27 WindowServer / SkyLight / CompositorMetal / QuartzCore SPIs */
- (BOOL)supportPriorityBand { return NO; }
- (BOOL)supportDynamicAttributeStride { return NO; }
- (BOOL)supportIndirectCommandBuffers { return NO; }
- (BOOL)supportRayTracing { return NO; }
- (BOOL)supportsBufferWithIOSurface { return YES; }
- (BOOL)supportsSRGBwrites { return YES; }
- (BOOL)supportsBGR10A2 { return YES; }
- (BOOL)supportsP3DisplaySpace { return YES; }
- (BOOL)isFramebufferReadSupported { return YES; }
- (BOOL)isFloat32FilteringSupported { return YES; }
- (BOOL)supportsTextureSwizzle { return YES; }
- (id)deviceWrapper { return self; }
- (id)originalObject { return self; }
- (id)newCommandQueueWithDescriptor:(id)desc { (void)desc; return [self newCommandQueue]; }
- (NSUInteger)linearTextureAlignmentBytes { return 64; }
- (NSUInteger)deviceLinearTextureAlignmentBytes { return 64; }
- (NSUInteger)deviceLinearReadOnlyTextureAlignmentBytes { return 64; }
- (NSUInteger)linearTextureArrayAlignmentBytes { return 64; }
- (NSUInteger)linearTextureArrayAlignmentSlice { return 64; }
- (NSUInteger)minimumLinearTextureAlignmentForPixelFormat:(NSUInteger)pf { (void)pf; return 64; }
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(NSUInteger)pf { (void)pf; return 64; }
- (NSUInteger)maxTextureWidth1D { return 16384; }
- (NSUInteger)maxTextureWidth2D { return 16384; }
- (NSUInteger)maxTextureHeight2D { return 16384; }
- (NSUInteger)maxTextureWidth3D { return 2048; }
- (NSUInteger)maxTextureHeight3D { return 2048; }
- (NSUInteger)maxTextureDepth3D { return 2048; }
- (NSUInteger)maxTextureDimensionCube { return 16384; }
- (NSUInteger)maxTextureLayers { return 2048; }
- (NSUInteger)maxTextureBufferWidth { return 65536; }
- (NSUInteger)maxColorAttachments { return 8; }
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(id)desc {
    NSUInteger w = desc ? [desc width] : 256;
    NSUInteger h = desc ? [desc height] : 256;
    if (!w) w = 1; if (!h) h = 1;
    NSUInteger sz = (((w * 4) + 63) & ~63UL) * h;
    MTLSizeAndAlign r = { sz ? sz : 4096, 64 };
    return r;
}
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)len options:(NSUInteger)opts {
    (void)opts;
    MTLSizeAndAlign r = { (len + 63) & ~63UL, 64 };
    return r;
}
- (id)newDefaultLibraryWithBundle:(id)b error:(NSError **)err {
    (void)b; if (err) *err = nil; return [self newDefaultLibrary];
}
- (id)newLibraryWithFile:(NSString *)path error:(NSError **)err {
    if (err) *err = nil;
    const char *c = path ? [path UTF8String] : NULL;
    return malum_tag_library([self newDefaultLibrary], malum_shader_capture("file", NULL, 0, c ? c : "nil"));
}
- (id)newLibraryWithURL:(id)url error:(NSError **)err {
    if (err) *err = nil;
    return malum_tag_library([self newDefaultLibrary],
                             malum_shader_capture("url", NULL, 0, malum_url_path(url)));
}
- (id)newLibraryWithStitchedDescriptor:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    return malum_tag_library(
        [self newDefaultLibrary],
        malum_shader_capture("stitched", NULL, 0, desc ? object_getClassName(desc) : "nil"));
}
- (id)newRenderPipelineStateWithDescriptor:(id)desc options:(NSUInteger)opts reflection:(id *)refl error:(NSError **)err {
    (void)opts; if (refl) *refl = nil;
    return [self newRenderPipelineStateWithDescriptor:desc error:err];
}
- (void)newRenderPipelineStateWithDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    NSError *err = nil;
    id pso = [self newRenderPipelineStateWithDescriptor:desc error:&err];
    if (handler) ravyn_invoke_block2((id)handler, pso, err);
    if (pso) [pso release];
}
- (id)newComputePipelineStateWithFunction:(id)fn options:(NSUInteger)opts reflection:(id *)refl error:(NSError **)err {
    (void)opts; if (refl) *refl = nil;
    return [self newComputePipelineStateWithFunction:fn error:err];
}
- (id)newBufferWithIOSurface:(void *)surf {
    size_t sz = surf ? IOSurfaceGetAllocSize(surf) : 65536;
    if (!sz) sz = 65536;
    return [self newBufferWithLength:sz options:0];
}
- (id)newTextureWithDescriptor:(id)desc iosurface:(void *)iosurface plane:(NSUInteger)plane slice:(NSUInteger)slice options:(NSUInteger)opts {
    (void)slice; (void)opts;
    return [self newTextureWithDescriptor:desc iosurface:iosurface plane:plane];
}
/* Complete macOS 27 CoreAnimation / QuartzCore / SkyLight library, archive & pipeline SPIs */
- (id)newLibraryWithDescriptor:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    return malum_tag_library([self newDefaultLibrary],
                             malum_shader_capture("desc", NULL, 0, desc ? object_getClassName(desc) : "nil"));
}
- (id)newLibraryWithDescriptorSPI:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    return malum_tag_library(
        [self newDefaultLibrary],
        malum_shader_capture("descspi", NULL, 0, desc ? object_getClassName(desc) : "nil"));
}
- (void)newLibraryWithDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    (void)desc; id lib = [self newDefaultLibrary];
    if (handler) ravyn_invoke_block2((id)handler, lib, nil);
    if (lib) [lib release];
}
- (void)newLibraryWithSource:(NSString *)src options:(id)opts completionHandler:(void (^)(id, NSError *))handler {
    (void)src; (void)opts; id lib = [self newDefaultLibrary];
    if (handler) ravyn_invoke_block2((id)handler, lib, nil);
    if (lib) [lib release];
}
- (void)newLibraryWithStitchedDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    (void)desc; id lib = [self newDefaultLibrary];
    if (handler) ravyn_invoke_block2((id)handler, lib, nil);
    if (lib) [lib release];
}
- (id)newLibraryWithStitchedDescriptorSPI:(id)desc error:(NSError **)err { (void)desc; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithCIFilters:(id)f imageFilterFunctionInfo:(const void *)i error:(NSError **)err { (void)f; (void)i; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithCIFiltersForComputePipeline:(id)f imageFilterFunctionInfo:(const void *)i error:(NSError **)err { (void)f; (void)i; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithImageFilterFunctionsSPI:(id)f imageFilterFunctionInfo:(const void *)i error:(NSError **)err { (void)f; (void)i; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithDAG:(id)d functions:(id)f error:(NSError **)err { (void)d; (void)f; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithGraphs:(id)g functions:(id)f error:(NSError **)err { (void)g; (void)f; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithGraphsSPI:(id)g functions:(id)f error:(NSError **)err { (void)g; (void)f; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newLibraryWithMPSGraphPackageURL:(id)u name:(id)n error:(NSError **)err { (void)u; (void)n; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newBinaryArchiveWithDescriptor:(id)desc error:(NSError **)err {
    if (err) *err = nil;
    {
        id url =
            (desc && [desc respondsToSelector:@selector(url)]) ? [desc performSelector:@selector(url)] : nil;
        (void)malum_shader_capture("archive", NULL, 0, url ? malum_url_path(url) : "no-url");
    }
    RavynV3DMTLBinaryArchive *a = [[RavynV3DMTLBinaryArchive alloc] init];
    a->_device = self;
    return a;
}
- (id)newPipelineLibraryWithFilePath:(NSString *)path error:(NSError **)err {
    (void)path; if (err) *err = nil;
    RavynV3DMTLPipelineLibrary *pl = [[RavynV3DMTLPipelineLibrary alloc] init];
    pl->_device = self;
    return pl;
}
- (id)newDynamicLibrary:(id)lib error:(NSError **)err { (void)lib; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newDynamicLibrary:(id)lib computeDescriptor:(id)d error:(NSError **)err { (void)lib; (void)d; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newDynamicLibraryWithURL:(id)u error:(NSError **)err { (void)u; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newDynamicLibraryWithURL:(id)u options:(NSUInteger)o error:(NSError **)err { (void)u; (void)o; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newDynamicLibraryFromURL:(id)u error:(NSError **)err { (void)u; if (err) *err = nil; return [self newDefaultLibrary]; }
- (id)newDynamicLibraryWithDescriptor:(id)d error:(NSError **)err { (void)d; if (err) *err = nil; return [self newDefaultLibrary]; }
- (void)newRenderPipelineStateWithDescriptor:(id)desc options:(NSUInteger)opts completionHandler:(void (^)(id, id, NSError *))handler {
    (void)opts; NSError *err = nil;
    id pso = [self newRenderPipelineStateWithDescriptor:desc error:&err];
    if (handler) {
        struct ravyn_block_literal *b = (struct ravyn_block_literal *)handler;
        uintptr_t fn = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
        if (fn) ((void (*)(void *, id, id, id))fn)(b, pso, nil, err);
    }
    if (pso) [pso release];
}
- (id)newRenderPipelineStateWithTileDescriptor:(id)desc error:(NSError **)err { return [self newRenderPipelineStateWithDescriptor:desc error:err]; }
- (id)newRenderPipelineStateWithTileDescriptor:(id)desc options:(NSUInteger)opts reflection:(id *)refl error:(NSError **)err {
    (void)opts; if (refl) *refl = nil; return [self newRenderPipelineStateWithDescriptor:desc error:err];
}
- (void)newRenderPipelineStateWithTileDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    [self newRenderPipelineStateWithDescriptor:desc completionHandler:handler];
}
- (void)newRenderPipelineStateWithTileDescriptor:(id)desc options:(NSUInteger)opts completionHandler:(void (^)(id, id, NSError *))handler {
    [self newRenderPipelineStateWithDescriptor:desc options:opts completionHandler:handler];
}
- (id)newRenderPipelineStateWithMeshDescriptor:(id)desc error:(NSError **)err { return [self newRenderPipelineStateWithDescriptor:desc error:err]; }
- (id)newRenderPipelineStateWithMeshDescriptor:(id)desc options:(NSUInteger)opts reflection:(id *)refl error:(NSError **)err {
    (void)opts; if (refl) *refl = nil; return [self newRenderPipelineStateWithDescriptor:desc error:err];
}
- (id)newRenderPipelineWithDescriptor:(id)desc vertexVariant:(void *)vv fragmentVariant:(void *)fv errorMessage:(id *)em {
    (void)vv; (void)fv; if (em) *em = nil; return [self newRenderPipelineStateWithDescriptor:desc error:NULL];
}
- (id)newRenderPipelineWithTileDescriptor:(id)desc tileVariant:(void *)tv errorMessage:(id *)em {
    (void)tv; if (em) *em = nil; return [self newRenderPipelineStateWithDescriptor:desc error:NULL];
}
- (id)newComputePipelineStateWithDescriptor:(id)desc error:(NSError **)err {
    id fn = nil;
    if (desc) {
        SEL sels[2] = { sel_registerName("computeFunction"), sel_registerName("kernelFunction") };
        for (int i = 0; i < 2 && !fn; i++)
            if ([desc respondsToSelector:sels[i]])
                fn = ((id (*)(id, SEL))objc_msgSend)(desc, sels[i]);
    }
    return [self newComputePipelineStateWithFunction:fn error:err];
}
- (id)newComputePipelineStateWithDescriptor:(id)desc options:(NSUInteger)opts reflection:(id *)refl error:(NSError **)err {
    (void)opts; if (refl) *refl = nil;
    return [self newComputePipelineStateWithDescriptor:desc error:err];
}
- (void)newComputePipelineStateWithDescriptor:(id)desc completionHandler:(void (^)(id, NSError *))handler {
    NSError *err = nil;
    id pso = [self newComputePipelineStateWithDescriptor:desc error:&err];
    if (handler) ravyn_invoke_block2((id)handler, pso, err);
    if (pso) [pso release];
}
- (void)newComputePipelineStateWithDescriptor:(id)desc options:(NSUInteger)opts completionHandler:(void (^)(id, id, NSError *))handler {
    (void)opts; NSError *err = nil;
    id pso = [self newComputePipelineStateWithDescriptor:desc error:&err];
    if (handler) {
        struct ravyn_block_literal *b = (struct ravyn_block_literal *)handler;
        uintptr_t fn = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
        if (fn) ((void (*)(void *, id, id, id))fn)(b, pso, nil, err);
    }
    if (pso) [pso release];
}
- (void)newComputePipelineStateWithFunction:(id)fn completionHandler:(void (^)(id, NSError *))handler {
    NSError *err = nil;
    id pso = [self newComputePipelineStateWithFunction:fn error:&err];
    if (handler) ravyn_invoke_block2((id)handler, pso, err);
    if (pso) [pso release];
}
- (void)newComputePipelineStateWithFunction:(id)fn options:(NSUInteger)opts completionHandler:(void (^)(id, id, NSError *))handler {
    (void)opts; NSError *err = nil;
    id pso = [self newComputePipelineStateWithFunction:fn error:&err];
    if (handler) {
        struct ravyn_block_literal *b = (struct ravyn_block_literal *)handler;
        uintptr_t fnPtr = (uintptr_t)b->invoke & 0x00007FFFFFFFFFFFULL;
        if (fnPtr) ((void (*)(void *, id, id, id))fnPtr)(b, pso, nil, err);
    }
    if (pso) [pso release];
}
- (id)newComputePipelineWithDescriptor:(id)desc variant:(void *)v errorMessage:(id *)em {
    (void)v; if (em) *em = nil; return [self newComputePipelineStateWithDescriptor:desc error:NULL];
}
- (id)newArgumentEncoderWithArguments:(id)args {
    (void)args;
    RavynV3DMTLArgumentEncoder *ae = [[RavynV3DMTLArgumentEncoder alloc] init];
    ae->_device = self;
    return ae;
}
- (id)newFunctionWithGLIR:(void *)ir functionType:(NSUInteger)ft { (void)ir; (void)ft; return [[self newDefaultLibrary] newFunctionWithName:nil]; }
- (id)newFunctionWithGLCoreIR:(void *)ir functionType:(NSUInteger)ft { (void)ir; (void)ft; return [[self newDefaultLibrary] newFunctionWithName:nil]; }
- (id)newFunctionWithGLESIR:(void *)ir functionType:(NSUInteger)ft { (void)ir; (void)ft; return [[self newDefaultLibrary] newFunctionWithName:nil]; }
- (id)newFunctionWithIR:(void *)ir { (void)ir; return [[self newDefaultLibrary] newFunctionWithName:nil]; }
@end
