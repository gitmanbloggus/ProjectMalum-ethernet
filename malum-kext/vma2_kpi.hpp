#pragma once
/* Clean-room freestanding C++20 Darwin/IOKit KPI layer for macOS 27.2.1 (vma2).
 *
 * All kernel symbol addresses and vtable slot indices are auto-generated from
 * vma2_arm64.img by gen_vma2_kpi.py (zero hardcoded offsets).
 */

#include <stddef.h>
#include <stdint.h>

#include "vma2_kpi_slots.hpp"

namespace ravyn {

using IOReturn = int32_t;
using IOOptionBits = uint32_t;
using IODirection = uint32_t;
using IOByteCount = uint64_t;
using addr64_t = uint64_t;
using task_t = void *;

/* Standard Darwin IOKit return codes */
inline constexpr IOReturn kIOReturnSuccess     = 0;
inline constexpr IOReturn kIOReturnError       = static_cast<IOReturn>(0xe00002bcU);
inline constexpr IOReturn kIOReturnNoMemory    = static_cast<IOReturn>(0xe00002bdU);
inline constexpr IOReturn kIOReturnBadArgument = static_cast<IOReturn>(0xe00002c2U);
inline constexpr IOReturn kIOReturnUnsupported = static_cast<IOReturn>(0xe00002c7U);
inline constexpr IOReturn kIOReturnIOError     = static_cast<IOReturn>(0xe00002caU);
inline constexpr IOReturn kIOReturnLockedWrite = static_cast<IOReturn>(0xe00002d3U);
inline constexpr IOReturn kIOReturnNotReady    = static_cast<IOReturn>(0xe00002d8U);
inline constexpr IOReturn kIOReturnOffline     = static_cast<IOReturn>(0xe00002d9U);
inline constexpr IOReturn kIOReturnNotOpen     = static_cast<IOReturn>(0xe00002cdU);
inline constexpr IOReturn kIOReturnBusy        = static_cast<IOReturn>(0xe00002d5U);
inline constexpr IOReturn kIOReturnNotFound    = static_cast<IOReturn>(0xe00002f0U);

/* IOMemoryDescriptor / IOBufferMemoryDescriptor flags (Darwin IOMemoryDescriptor.h):
 *   kIODirectionIn  = 0x1 (device -> host RAM, i.e. READ)
 *   kIODirectionOut = 0x2 (host RAM -> device, i.e. WRITE) */
inline constexpr IODirection  kIODirectionIn            = 0x1u;
inline constexpr IODirection  kIODirectionOut           = 0x2u;
inline constexpr IODirection  kIODirectionInOut         = 0x3u;
inline constexpr IOOptionBits kIOMemoryKernelUserShared = 0x00000100u;

inline constexpr size_t kHostPageSize = 16384u;  /* Apple ARM64 16 KiB pages */

/* Opaque Darwin / IOKit / BSD Networking types */
struct IOLock;
struct ifnet;
struct mbuf;
using ifnet_t = ifnet *;
using mbuf_t = mbuf *;
using errno_t = int;
using protocol_family_t = uint32_t;
using ifnet_family_t = uint32_t;
using ifnet_offload_t = uint32_t;
using mbuf_how_t = uint32_t;
using mbuf_csum_performed_flags_t = uint32_t;

struct sockaddr;
struct sockaddr_dl {
    uint8_t sdl_len;
    uint8_t sdl_family;
    uint16_t sdl_index;
    uint8_t sdl_type;
    uint8_t sdl_nlen;
    uint8_t sdl_alen;
    uint8_t sdl_slen;
    char sdl_data[12];
};

struct ifnet_stat_increment_param {
    uint32_t packets_in;
    uint32_t bytes_in;
    uint32_t errors_in;
    uint32_t packets_out;
    uint32_t bytes_out;
    uint32_t errors_out;
    uint32_t collisions;
    uint32_t dropped;
};

struct ifnet_init_params {
    const void *uniqueid;
    uint32_t uniqueid_len;
    const char *name;
    uint32_t unit;
    ifnet_family_t family;
    uint32_t type;
    errno_t (*output)(ifnet_t, mbuf_t);
    errno_t (*demux)(ifnet_t, mbuf_t, char *, protocol_family_t *);
    errno_t (*add_proto)(ifnet_t, protocol_family_t, const void *, uint32_t);
    errno_t (*del_proto)(ifnet_t, protocol_family_t);
    errno_t (*check_multi)(ifnet_t, const sockaddr *);
    errno_t (*framer)(ifnet_t, mbuf_t *, const sockaddr *, const char *, const char *, uint32_t *, uint32_t *);
    void *softc;
    errno_t (*ioctl)(ifnet_t, unsigned long, void *);
    errno_t (*set_bpf_tap)(ifnet_t, uint32_t, void *);
    void (*detach)(ifnet_t);
    void (*event)(ifnet_t, const void *);
    const void *broadcast_addr;
    uint32_t broadcast_len;
};
struct OSObject;
struct OSMetaClass;
struct OSDictionary;
struct IORegistryPlane;
struct IOService;
struct IOUserClient;
struct IOMemoryDescriptor;
struct IOMemoryMap;
struct IOBufferMemoryDescriptor;
struct OSData;
struct IOSurface;
struct IOSurfaceRoot;

struct IOStorageAttributes {
    uint32_t options;
    uint32_t reserved0;
    uint64_t reserved[4];
};

using IOStorageCompletionAction = void (*)(void *target, void *parameter,
                                           IOReturn status, uint64_t actualByteCount);

struct IOStorageCompletion {
    void *target;
    IOStorageCompletionAction action;
    void *parameter;
};

/* Verified macOS 27 ARM64 IOExternalMethodArguments layout */
struct IOExternalMethodArguments {
    uint32_t version;
    uint32_t selector;
    uint32_t asyncWakePort;
    uint32_t _pad0;
    uint64_t *asyncReference;
    uint32_t asyncReferenceCount;
    uint32_t _pad1;
    const uint64_t *scalarInput;
    uint32_t scalarInputCount;
    uint32_t _pad2;
    const void *structureInput;
    uint32_t structureInputSize;
    uint32_t _pad3;
    IOMemoryDescriptor *structureInputDescriptor;
    uint64_t *scalarOutput;
    uint32_t scalarOutputCount;
    uint32_t _pad4;
    void *structureOutput;
    uint32_t structureOutputSize;
    uint32_t _pad5;
    IOMemoryDescriptor *structureOutputDescriptor;
    uint32_t structureOutputMaximumSize;
    uint32_t _pad6;
};

struct IOExternalMethodDispatch;

using IOThreadFunc = void (*)(void *arg);

}  // namespace ravyn

/* Kernel KPI symbols provided by vma2_kpi_addrs.ld */
extern "C" {

void kpi_IOLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kpi_IODelay(unsigned int microseconds);
void kpi_IOSleep(unsigned int milliseconds);
uintptr_t kpi_ml_io_map(uint64_t phys_addr, uint64_t size);
void *kpi_IOMallocData(size_t size);
void kpi_IOFreeData(void *address, size_t size);
ravyn::IOLock *kpi_IOLockAlloc(void);
void kpi_IOLockLock(ravyn::IOLock *lock);
void kpi_IOLockUnlock(ravyn::IOLock *lock);
void kpi_IOLockFree(ravyn::IOLock *lock);
char *kpi_PE_boot_args(void);
int kpi_PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_len);
void kpi_clock_get_uptime(uint64_t *result);
void kpi_absolutetime_to_nanoseconds(uint64_t abstime, uint64_t *result);
void *kpi_IOCreateThread(ravyn::IOThreadFunc fn, void *arg);
void *kpi_current_thread(void);
int kpi_thread_policy_set(void *thread, uint32_t flavor, const uint32_t *policy_info, uint32_t count);
void kpi_nanoseconds_to_absolutetime(uint64_t nanoseconds, uint64_t *result);
int kpi_IOFindBSDRoot(char *rootName, unsigned int rootNameSize, uint32_t *rootDev, uint32_t *flags);
int kpi_OSKextLoadKextWithIdentifier(const char *kext_id);

/* OSMetaClass / OSObject */
void *kpi_OSMetaClass_preModLoad(const char *kmodName);
int kpi_OSMetaClass_postModLoad(void *loadHandle);
void kpi_OSMetaClass_ctor(ravyn::OSMetaClass *self, const char *className,
                          const ravyn::OSMetaClass *superClass, unsigned int classSize);
void kpi_OSMetaClass_instanceConstructed(const ravyn::OSMetaClass *self);
void kpi_OSObject_retain(const ravyn::OSObject *self);
void kpi_OSObject_release(const ravyn::OSObject *self);
ravyn::OSData *kpi_OSData_withBytes(const void *bytes, unsigned int numBytes);

/* IORegistryEntry / IOService / Display */
struct PE_Video {
    unsigned long v_baseAddr;
    unsigned long v_rowBytes;
    unsigned long v_width;
    unsigned long v_height;
    unsigned long v_depth;
    unsigned long v_display;
    char v_pixelFormat[64];
    unsigned long v_offset;
    unsigned long v_length;
    unsigned char v_rotate;
    unsigned char v_scale;
    char reserved1[2];
    long reserved2;
};

ravyn::IOService *kpi_IOService_getResourceService(void);
ravyn::IOService *kpi_IOService_getPlatform(void);
ravyn::OSDictionary *kpi_IOService_serviceMatching(const char *name, ravyn::OSDictionary *table);
ravyn::IOService *kpi_IOService_copyMatchingService(ravyn::OSDictionary *matching);
ravyn::IOReturn kpi_IOPlatformExpert_getConsoleInfo(ravyn::IOService *platform, PE_Video *displayInfo);
ravyn::IOReturn kpi_IOPlatformExpert_setConsoleInfo(ravyn::IOService *platform, PE_Video *displayInfo,
                                                    unsigned int op);
ravyn::IOService *kpi_IOBootFramebuffer_alloc(const ravyn::OSMetaClass *mc);
ravyn::IOService *kpi_IOBootFramebuffer_probe(ravyn::IOService *self, ravyn::IOService *provider, int32_t *score);
ravyn::IOService *kpi_IOService_alloc(const ravyn::OSMetaClass *mc);
void kpi_IOService_ctor(ravyn::IOService *self, const ravyn::OSMetaClass *mc);
bool kpi_IOService_init(ravyn::IOService *self, ravyn::OSDictionary *props);
bool kpi_IOService_attach(ravyn::IOService *self, ravyn::IOService *provider);
bool kpi_IOService_start(ravyn::IOService *self, ravyn::IOService *provider);
void kpi_IOService_registerService(ravyn::IOService *self, ravyn::IOOptionBits options);
void kpi_IOService_publishResource(const char *key, ravyn::OSObject *value);
void kpi_IORTC_ctor(ravyn::IOService *self, const ravyn::OSMetaClass *mc);
bool kpi_IOService_terminate(ravyn::IOService *self, ravyn::IOOptionBits options);
void kpi_clock_initialize_calendar(void);
bool kpi_IOService_terminate(ravyn::IOService *self, ravyn::IOOptionBits options);
void kpi_IORegistryEntry_setName(void *self, const char *name, const ravyn::IORegistryPlane *plane);
bool kpi_IORegistryEntry_setPropStr(void *self, const char *key, const char *val);
bool kpi_IORegistryEntry_setPropU64(void *self, const char *key, uint64_t val, unsigned int bits);
bool kpi_IORegistryEntry_setPropBool(void *self, const char *key, bool val);
bool kpi_IORegistryEntry_setPropObj(void *self, const char *key, ravyn::OSObject *val);
uint64_t kpi_IORegistryEntry_getRegistryEntryID(void *self);

/* IOBlockStorageDevice */
void kpi_IOBlockStorageDevice_ctor(void *self, const ravyn::OSMetaClass *mc);
bool kpi_IOBlockStorageDevice_init(void *self, ravyn::OSDictionary *props);

/* IOUserClient, IOAccelerator, IOGPU, IOMobileFramebuffer, IOEthernetInterface */
void kpi_IOUserClient_ctor(void *self, const ravyn::OSMetaClass *mc);
ravyn::IOReturn kpi_IOUserClient_clientHasPrivilege(void *securityToken, const char *privilegeName);
bool kpi_IOUserClient_initWithTask4(void *self, ravyn::task_t task, void *securityID,
                                    uint32_t type, ravyn::OSDictionary *properties);
void kpi_IOAccelerator_ctor(void *self, const ravyn::OSMetaClass *mc);
void kpi_IOGPU_ctor(void *self, const ravyn::OSMetaClass *mc);
void kpi_IOMobileFramebuffer_ctor(void *self, const ravyn::OSMetaClass *mc);
void kpi_IOMobileFramebufferLegacy_ctor(void *self, const ravyn::OSMetaClass *mc);
void kpi_IOEthernetInterface_ctor(void *self, const ravyn::OSMetaClass *mc);

/* IOMobileFramebufferLegacy display driver (iomfb_pi5.cpp) */
bool kpi_IOMobileFramebufferLegacy_init(void *self, ravyn::OSDictionary *props);
void kpi_IOMFBLegacy_update_swap_info_state_gated(void *self, void *swap_request, uint32_t state);
void kpi_IOMFBLegacy_swap_info_notify_dispatch_gated(void *self, void *swap_info_blob);
ravyn::IOReturn kpi_IOUserClient_sendAsyncResult64WithOptions(uint64_t *reference, ravyn::IOReturn result,
                                                              uint64_t *args, uint32_t num_args,
                                                              uint32_t options);
ravyn::OSObject *kpi_IOAVVideoTimingElement_withData(const void *timing_data, uint32_t standard_type,
                                                     uint32_t timing_standard);
ravyn::OSObject *kpi_IOAVVideoColorElement_withCapabilities(uint32_t standard_type, uint32_t depth,
                                                            uint32_t pixel_encoding, uint32_t dynamic_range,
                                                            uint32_t eotf, uint32_t colorimetry, bool dsc,
                                                            const ravyn::OSDictionary *a,
                                                            const ravyn::OSDictionary *b,
                                                            const ravyn::OSDictionary *c, const void *set);
ravyn::OSObject *kpi_OSArray_withCapacity(unsigned int capacity);
bool kpi_OSArray_setObject(ravyn::OSObject *array, const ravyn::OSObject *object);
ravyn::OSObject *kpi_OSDictionary_withCapacity(unsigned int capacity);
bool kpi_OSDictionary_setObject(ravyn::OSObject *dict, const char *key, const ravyn::OSObject *object);
/* XNU declares these as `OSBoolean * const &`: the symbol holds the address of the singleton pointer. */
extern ravyn::OSObject *const *const kpi_kOSBooleanTrue;
extern ravyn::OSObject *const *const kpi_kOSBooleanFalse;
uint32_t kpi_IOSurface_getLockSeed(const ravyn::IOSurface *surf);
/* IOSurface::getImageOriginAndExtents() returns this 24-byte struct indirectly (x8), in surface pixels. */
struct IOSurfaceImageExtents {
    uint32_t origin_x, origin_y;
    uint32_t width, height;
    uint32_t hotspot_x, hotspot_y;
};
IOSurfaceImageExtents kpi_IOSurface_getImageOriginAndExtents(ravyn::IOSurface *surf);
/* Records a vertical blank: frame counter, VBL timestamp and interval (the swap-done notification carries it). */
void kpi_IOMFBLegacy_note_vbl_ISR(void *self, uint32_t nominal_period_ns);
void *kpi_memcpy(void *dst, const void *src, size_t len);
void kpi_bzero(void *dst, size_t len);

/* IOSurface */
ravyn::IOSurface *kpi_IOSurfaceRoot_lookupSurface(ravyn::IOSurfaceRoot *root, uint32_t surfaceID, ravyn::task_t task);
ravyn::IOMemoryDescriptor *kpi_IOSurface_getMemoryDescriptor(const ravyn::IOSurface *surf);
uint32_t kpi_IOSurface_getWidth(const ravyn::IOSurface *surf);
uint32_t kpi_IOSurface_getHeight(const ravyn::IOSurface *surf);
uint32_t kpi_IOSurface_getBytesPerRow(const ravyn::IOSurface *surf);
uint32_t kpi_IOSurface_getBytesPerElement(const ravyn::IOSurface *surf);
uint32_t kpi_IOSurface_getPixelFormat(const ravyn::IOSurface *surf);
/* Returns a retained object (caller releases) or null. */
ravyn::OSObject *kpi_IOSurface_copyValue(const ravyn::IOSurface *surf, const char *key, uint32_t *err);
/* Fills an IOSurfaceColorAndSpatialKeysStruct (private layout); *size is in/out. */
int32_t kpi_IOSurface_getBulkAttachments(const ravyn::IOSurface *surf, void *out, unsigned long *size);
const char *kpi_OSMetaClass_getClassName(const ravyn::OSMetaClass *meta);
const char *kpi_OSString_getCStringNoCopy(const ravyn::OSObject *str);
const void *kpi_OSData_getBytesNoCopy(const ravyn::OSObject *data);
unsigned int kpi_OSData_getLength(const ravyn::OSObject *data);

/* IOMemoryDescriptor / IOBufferMemoryDescriptor / IOMemoryMap */
ravyn::IOMemoryDescriptor *kpi_IOMemoryDescriptor_withPhysicalAddress(
    ravyn::addr64_t address, ravyn::IOByteCount withLength, ravyn::IODirection withDirection);
ravyn::IOMemoryMap *kpi_IOMemoryDescriptor_map(ravyn::IOMemoryDescriptor *self, ravyn::IOOptionBits options);
uintptr_t kpi_IOMemoryMap_getVirtualAddress(ravyn::IOMemoryMap *self);
ravyn::IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_withOptions(
    ravyn::IOOptionBits options, size_t capacity, size_t alignment);
void *kpi_IOBufferMemoryDescriptor_getBytesNoCopy(ravyn::IOBufferMemoryDescriptor *self);
ravyn::IODirection kpi_IOMemoryDescriptor_getDirection(const ravyn::IOMemoryDescriptor *self);
ravyn::IOByteCount kpi_IOMemoryDescriptor_getLength(const ravyn::IOMemoryDescriptor *self);
ravyn::IOByteCount kpi_IOMemoryDescriptor_readBytes(ravyn::IOMemoryDescriptor *self,
                                                    ravyn::IOByteCount offset, void *bytes,
                                                    ravyn::IOByteCount withLength);
ravyn::IOByteCount kpi_IOMemoryDescriptor_writeBytes(ravyn::IOMemoryDescriptor *self,
                                                     ravyn::IOByteCount offset, const void *bytes,
                                                     ravyn::IOByteCount withLength);
ravyn::IOReturn kpi_IOGeneralMemoryDescriptor_prepare(ravyn::IOMemoryDescriptor *self,
                                                      ravyn::IODirection forDirection);
ravyn::IOReturn kpi_IOGeneralMemoryDescriptor_complete(ravyn::IOMemoryDescriptor *self,
                                                       ravyn::IODirection forDirection);
ravyn::addr64_t kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(ravyn::IOMemoryDescriptor *self,
                                                                 ravyn::IOByteCount offset,
                                                                 ravyn::IOByteCount *length,
                                                                 ravyn::IOOptionBits options);

/* BSD Networking KPI (ifnet, ether, mbuf, bpf) */
ravyn::errno_t kpi_ifnet_allocate(const ravyn::ifnet_init_params *init, ravyn::ifnet_t *interface);
ravyn::errno_t kpi_ifnet_attach(ravyn::ifnet_t interface, const ravyn::sockaddr_dl *ll_addr);
ravyn::errno_t kpi_ifnet_input_extended(ravyn::ifnet_t interface, ravyn::mbuf_t first_packet,
                                        ravyn::mbuf_t last_packet,
                                        const ravyn::ifnet_stat_increment_param *stats);
void *kpi_ifnet_softc(ravyn::ifnet_t interface);
uint16_t kpi_ifnet_flags(ravyn::ifnet_t interface);
ravyn::errno_t kpi_ifnet_set_flags(ravyn::ifnet_t interface, uint16_t new_flags, uint16_t mask);
ravyn::errno_t kpi_ifnet_set_eflags(ravyn::ifnet_t interface, uint32_t new_flags, uint32_t mask);
ravyn::errno_t kpi_ifnet_set_offload(ravyn::ifnet_t interface, ravyn::ifnet_offload_t offload);
ravyn::errno_t kpi_ifnet_set_mtu(ravyn::ifnet_t interface, uint32_t mtu);
ravyn::errno_t kpi_ifnet_set_addrlen(ravyn::ifnet_t interface, uint8_t addrlen);
ravyn::errno_t kpi_ifnet_set_hdrlen(ravyn::ifnet_t interface, uint8_t hdrlen);
ravyn::errno_t kpi_ifnet_set_baudrate(ravyn::ifnet_t interface, uint64_t baudrate);
ravyn::errno_t kpi_ifnet_set_lladdr(ravyn::ifnet_t interface, const void *lladdr, size_t lladdr_len);
ravyn::errno_t kpi_ifnet_stat_increment_out(ravyn::ifnet_t interface, uint64_t packets_out,
                                            uint64_t bytes_out, uint64_t errors_out);
ravyn::errno_t kpi_ifnet_link_status_report(ravyn::ifnet_t interface, const void *buffer, size_t buffer_len);
ravyn::errno_t kpi_ether_demux(ravyn::ifnet_t interface, ravyn::mbuf_t packet, char *header,
                               ravyn::protocol_family_t *protocol_family);
ravyn::errno_t kpi_ether_frameout(ravyn::ifnet_t interface, ravyn::mbuf_t *packet,
                                  const ravyn::sockaddr *dest, const char *dest_lladdr,
                                  const char *frame_type, uint32_t *prepend_len, uint32_t *postpend_len);
ravyn::errno_t kpi_ether_add_proto(ravyn::ifnet_t interface, ravyn::protocol_family_t protocol_family,
                                   const void *demux_list, uint32_t demux_count);
ravyn::errno_t kpi_ether_del_proto(ravyn::ifnet_t interface, ravyn::protocol_family_t protocol_family);
ravyn::errno_t kpi_ether_check_multi(ravyn::ifnet_t interface, const ravyn::sockaddr *multicast);
ravyn::errno_t kpi_ether_ioctl(ravyn::ifnet_t interface, uint32_t command, void *data);
ravyn::errno_t kpi_mbuf_allocpacket(ravyn::mbuf_how_t how, size_t packetlen,
                                    unsigned int *maxchunks, ravyn::mbuf_t *mbuf);
void kpi_mbuf_freem(ravyn::mbuf_t mbuf);
void *kpi_mbuf_data(ravyn::mbuf_t mbuf);
size_t kpi_mbuf_len(const ravyn::mbuf_t mbuf);
void kpi_mbuf_setlen(ravyn::mbuf_t mbuf, size_t len);
ravyn::errno_t kpi_mbuf_setdata(ravyn::mbuf_t mbuf, void *data, size_t len);
ravyn::addr64_t kpi_mbuf_data_to_physical(void *ptr);
ravyn::mbuf_t kpi_mbuf_next(const ravyn::mbuf_t mbuf);
ravyn::errno_t kpi_mbuf_setnextpkt(ravyn::mbuf_t mbuf, ravyn::mbuf_t next);
size_t kpi_mbuf_pkthdr_len(const ravyn::mbuf_t mbuf);
void kpi_mbuf_pkthdr_setlen(ravyn::mbuf_t mbuf, size_t len);
ravyn::errno_t kpi_mbuf_pkthdr_setrcvif(ravyn::mbuf_t mbuf, ravyn::ifnet_t ifp);
void kpi_mbuf_pkthdr_setheader(ravyn::mbuf_t mbuf, void *header);
ravyn::errno_t kpi_mbuf_set_csum_performed(ravyn::mbuf_t mbuf,
                                           ravyn::mbuf_csum_performed_flags_t flags, uint32_t value);
ravyn::errno_t kpi_mbuf_copydata(const ravyn::mbuf_t mbuf, size_t offset, size_t length, void *out_data);
void kpi_bpfattach(ravyn::ifnet_t ifp, uint32_t dlt, uint32_t hdrlen);
void kpi_bpf_tap_in(ravyn::ifnet_t ifp, uint32_t dlt, ravyn::mbuf_t packet, void *header, size_t header_len);
void kpi_bpf_tap_out(ravyn::ifnet_t ifp, uint32_t dlt, ravyn::mbuf_t packet, void *header, size_t header_len);

/* IOHIDDevice & OSString/OSNumber KPIs (RP1 USB 3.0 xHCI HID) */
ravyn::OSObject *kpi_OSString_withCString(const char *cstr);
ravyn::OSObject *kpi_OSNumber_withNumber(uint64_t value, uint32_t num_bits);
void kpi_IOHIDDevice_ctor(void *self, const ravyn::OSMetaClass *meta);
bool kpi_IOHIDDevice_init(void *self, ravyn::OSDictionary *dict);
bool kpi_IOHIDDevice_start(void *self, ravyn::IOService *provider);
ravyn::IOReturn kpi_IOHIDDevice_handleReport(void *self, ravyn::IOMemoryDescriptor *report,
                                             uint32_t report_type, uint32_t options);

/* Base vtable symbols & gMetaClass singletons */
extern const uint64_t kpi_vtable_OSMetaClass[];
extern const uint64_t kpi_vtable_IOService[];
extern const uint64_t kpi_vtable_IOBlockStorageDevice[];
extern const uint64_t kpi_vtable_IOUserClient[];
extern const uint64_t kpi_vtable_IOAccelerator[];
extern const uint64_t kpi_vtable_IOGPU[];
extern const uint64_t kpi_vtable_IOMobileFramebuffer[];
extern const uint64_t kpi_vtable_IOMobileFramebufferLegacy[];
extern const uint64_t kpi_vtable_IOEthernetInterface[];
extern const uint64_t kpi_vtable_IOHIDDevice[];
extern const uint64_t kpi_vtable_IORTC[];
extern const ravyn::OSMetaClass kpi_gMetaClass_IOService;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOBlockStorageDevice;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOUserClient;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOAccelerator;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOGPU;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOBootFramebuffer;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOMobileFramebuffer;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOMobileFramebufferLegacy;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOEthernetInterface;
extern const ravyn::OSMetaClass kpi_gMetaClass_IOHIDDevice;
extern const ravyn::OSMetaClass kpi_gMetaClass_IORTC;

}  // extern "C"

namespace ravyn {

/* Put the calling kernel thread on the time-constraint (real-time) policy: every `period_us` it needs up to
 * `computation_us` of CPU. Real-time threads run ahead of every timeshare thread and their timers are not
 * coalesced, so a saturated userspace can no longer delay a polling driver thread by seconds. XNU demotes a
 * thread that overruns its computation budget, so a runaway loop cannot monopolise a core.
 * Returns the kern_return_t of thread_policy_set (0 = success). */
inline int make_current_thread_realtime(uint32_t period_us, uint32_t computation_us) noexcept {
    constexpr uint32_t kThreadTimeConstraintPolicy = 2u; /* THREAD_TIME_CONSTRAINT_POLICY */
    uint64_t period = 0u, computation = 0u;
    kpi_nanoseconds_to_absolutetime(static_cast<uint64_t>(period_us) * 1000u, &period);
    kpi_nanoseconds_to_absolutetime(static_cast<uint64_t>(computation_us) * 1000u, &computation);
    /* struct thread_time_constraint_policy { period, computation, constraint; boolean_t preemptible; } */
    const uint32_t policy[4] = {static_cast<uint32_t>(period), static_cast<uint32_t>(computation),
                                static_cast<uint32_t>(period), 1u};
    return kpi_thread_policy_set(kpi_current_thread(), kThreadTimeConstraintPolicy, policy, 4u);
}

} // namespace ravyn

namespace ravyn {

/* Minimal freestanding memory helpers (avoids compiler calls to libc memcpy/memset) */
extern "C" void ravyn_darwin_iolog_tramp(const char *fmt, const uint64_t *args, size_t count);

template <typename T>
inline uint64_t to_darwin_vararg(T v) noexcept {
    if constexpr (__is_pointer(T)) {
        return reinterpret_cast<uint64_t>(v);
    } else {
        return static_cast<uint64_t>(v);
    }
}

/* Darwin ARM64 PCS passes variadic arguments on the stack (unlike ELF AAPCS64 x1..x7).
 * klog() marshals all arguments cleanly onto [sp + 0..] before calling XNU's _IOLog. */
template <typename... Args>
inline void klog(const char *fmt, Args... args) noexcept {
    if constexpr (sizeof...(Args) == 0) {
        ravyn_darwin_iolog_tramp(fmt, nullptr, 0u);
    } else {
        const uint64_t packed[sizeof...(Args)] = {to_darwin_vararg(args)...};
        ravyn_darwin_iolog_tramp(fmt, packed, sizeof...(Args));
    }
}

inline void mem_zero(void *dst, size_t len) noexcept {
    auto *p = static_cast<uint8_t *>(dst);
    for (size_t i = 0; i < len; ++i) p[i] = 0;
}

inline void mem_copy(void *dst, const void *src, size_t len) noexcept {
    auto *d = static_cast<uint8_t *>(dst);
    const auto *s = static_cast<const uint8_t *>(src);
    for (size_t i = 0; i < len; ++i) d[i] = s[i];
}

inline uint64_t now_usec() noexcept {
    uint64_t abstime = 0;
    uint64_t ns = 0;
    kpi_clock_get_uptime(&abstime);
    kpi_absolutetime_to_nanoseconds(abstime, &ns);
    return ns / 1000ULL;
}

/* Sub-millisecond hardware timer spin via ARM Generic Timer (CNTVCT_EL0 / CNTFRQ_EL0).
 * Deterministic across all cores without triggering a sleeping timer callout. */
inline void udelay(uint32_t us) noexcept {
    if (us == 0u) return;
    uint64_t freq = 0;
    uint64_t start = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq == 0u) freq = 54000000ULL;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(start));
    const uint64_t ticks = (static_cast<uint64_t>(us) * freq + 999999ULL) / 1000000ULL;
    for (;;) {
        uint64_t cur = 0;
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cur));
        if ((cur - start) >= ticks) break;
    }
}

inline void cpu_cache_clean_inv(void *vaddr, size_t len) noexcept {
    uintptr_t p = reinterpret_cast<uintptr_t>(vaddr) & ~63ULL;
    const uintptr_t end = reinterpret_cast<uintptr_t>(vaddr) + len;
    __asm__ volatile("dsb sy" ::: "memory");
    for (; p < end; p += 64) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

inline void complete_storage(IOStorageCompletion *completion, IOReturn status,
                             uint64_t actualBytes) noexcept {
    if (completion && completion->action) {
        completion->action(completion->target, completion->parameter, status, actualBytes);
    }
}

/* Device-nGnRnE MMIO region backed by XNU ml_io_map() */
class MmioRegion {
public:
    bool map(uint64_t phys, size_t size) noexcept {
        const uint64_t page_base = phys & ~(static_cast<uint64_t>(kHostPageSize) - 1ULL);
        const uint64_t offset = phys - page_base;
        const size_t map_len = (offset + size + kHostPageSize - 1u) & ~(kHostPageSize - 1u);
        const uintptr_t va = kpi_ml_io_map(page_base, map_len);
        if (va == 0) return false;
        base_ = reinterpret_cast<volatile uint8_t *>(va + offset);
        size_ = size;
        return true;
    }

    bool valid() const noexcept { return base_ != nullptr; }
    volatile uint8_t *raw() const noexcept { return base_; }

    uint16_t rd16(uint32_t off) const noexcept {
        const uint16_t v = *reinterpret_cast<const volatile uint16_t *>(base_ + off);
        __asm__ volatile("dmb ld" ::: "memory");
        return v;
    }

    void wr16(uint32_t off, uint16_t val) const noexcept {
        __asm__ volatile("dmb st" ::: "memory");
        *reinterpret_cast<volatile uint16_t *>(base_ + off) = val;
        __asm__ volatile("dsb sy" ::: "memory");
    }

    uint32_t rd32(uint32_t off) const noexcept {
        const uint32_t v = *reinterpret_cast<const volatile uint32_t *>(base_ + off);
        __asm__ volatile("dmb ld" ::: "memory");
        return v;
    }

    void wr32(uint32_t off, uint32_t val) const noexcept {
        __asm__ volatile("dmb st" ::: "memory");
        *reinterpret_cast<volatile uint32_t *>(base_ + off) = val;
        __asm__ volatile("dsb sy" ::: "memory");
    }

private:
    volatile uint8_t *base_ = nullptr;
    size_t size_ = 0;
};

/* Clone a kernel C++ vtable into IOMallocData() storage and return its vptr (&table[2]). */
inline uint64_t *clone_vtable(const uint64_t *src_ztv, uint32_t num_slots) noexcept {
    const size_t words = static_cast<size_t>(num_slots) + 2u;
    auto *copy = static_cast<uint64_t *>(kpi_IOMallocData(words * sizeof(uint64_t)));
    if (!copy) return nullptr;
    for (size_t i = 0; i < words; ++i) copy[i] = src_ztv[i];
    return copy + 2;
}

template <typename Fn>
inline void set_vslot(uint64_t *vptr, uint32_t slot, Fn fn) noexcept {
    vptr[slot] = reinterpret_cast<uint64_t>(fn);
}

inline void install_vptr(void *obj, const uint64_t *vptr) noexcept {
    *reinterpret_cast<const uint64_t **>(obj) = vptr;
}

/* Custom runtime OSMetaClass storage (sizeof(OSMetaClass) == 40B; we reserve 64B). */
struct alignas(8) CustomMetaClass {
    uint8_t storage[64];
    uint64_t *vptr;

    OSMetaClass *as_meta() noexcept { return reinterpret_cast<OSMetaClass *>(storage); }
    const OSMetaClass *as_meta() const noexcept {
        return reinterpret_cast<const OSMetaClass *>(storage);
    }

    bool init(const char *name, const OSMetaClass *super_mc, uint32_t instance_size,
              OSObject *(*alloc_fn)(const OSMetaClass *)) noexcept {
        mem_zero(storage, sizeof(storage));
        vptr = clone_vtable(kpi_vtable_OSMetaClass, kpi::kVtableSlotsOSMetaClass);
        if (!vptr) return false;
        kpi_OSMetaClass_ctor(as_meta(), name, super_mc, instance_size);
        set_vslot(vptr, kpi::kSlotMetaClassAlloc, alloc_fn);
        install_vptr(storage, vptr);
        return true;
    }
};

} // namespace ravyn
