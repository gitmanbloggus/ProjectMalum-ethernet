#!/usr/bin/env python3
"""Auto-generate exact macOS 27.2.1 (vma2) IOKit KPI linker definitions and
vtable slot indices directly from vma2_arm64.img (zero hardcoded magic offsets).

Outputs:
  - <out_dir>/vma2_kpi_addrs.ld   : Linker PROVIDE() bindings for all kernel KPIs
  - <out_dir>/vma2_kpi_slots.hpp  : Verified vtable slot indices & sizes
"""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
from pathlib import Path

VIRT_BASE = 0xfffffe0007004000

# Required kernel KPI symbols exported to C++20 pi5_kext via linker PROVIDE().
# Tuple: (linker_symbol_name, mach_o_symbol_name)
REQUIRED_KPIS: list[tuple[str, str]] = [
    ("kpi_IOLog", "_IOLog"),
    ("kpi_IODelay", "_IODelay"),
    ("kpi_IOSleep", "_IOSleep"),
    ("kpi_ml_io_map", "_ml_io_map"),
    ("kpi_IOMallocData", "_IOMallocData"),
    ("kpi_IOFreeData", "_IOFreeData"),
    ("kpi_IOLockAlloc", "_IOLockAlloc"),
    ("kpi_IOLockLock", "_IOLockLock"),
    ("kpi_IOLockUnlock", "_IOLockUnlock"),
    ("kpi_IOLockFree", "_IOLockFree"),
    ("kpi_PE_boot_args", "_PE_boot_args"),
    ("kpi_PE_parse_boot_argn", "_PE_parse_boot_argn"),
    ("kpi_clock_get_uptime", "_clock_get_uptime"),
    ("kpi_absolutetime_to_nanoseconds", "_absolutetime_to_nanoseconds"),
    ("kpi_IOCreateThread", "_IOCreateThread"),
    ("kpi_current_thread", "_current_thread"),
    ("kpi_thread_policy_set", "_thread_policy_set"),
    ("kpi_nanoseconds_to_absolutetime", "_nanoseconds_to_absolutetime"),
    ("kpi_IOFindBSDRoot", "_IOFindBSDRoot"),
    ("kpi_OSKextLoadKextWithIdentifier", "_OSKextLoadKextWithIdentifier"),
    # OSMetaClass & OSObject
    ("kpi_OSMetaClass_preModLoad", "__ZN11OSMetaClass10preModLoadEPKc"),
    ("kpi_OSMetaClass_postModLoad", "__ZN11OSMetaClass11postModLoadEPv"),
    ("kpi_OSMetaClass_ctor", "__ZN11OSMetaClassC2EPKcPKS_j"),
    ("kpi_OSMetaClass_instanceConstructed", "__ZNK11OSMetaClass19instanceConstructedEv"),
    ("kpi_OSObject_retain", "__ZNK8OSObject6retainEv"),
    ("kpi_OSObject_release", "__ZNK8OSObject7releaseEv"),
    ("kpi_OSData_withBytes", "__ZN6OSData9withBytesEPKvj"),
    # IORegistryEntry & IOService
    ("kpi_IOService_getResourceService", "__ZN9IOService18getResourceServiceEv"),
    ("kpi_IOService_getPlatform", "__ZN9IOService11getPlatformEv"),
    ("kpi_IOService_serviceMatching", "__ZN9IOService15serviceMatchingEPKcP12OSDictionary"),
    ("kpi_IOService_copyMatchingService", "__ZN9IOService19copyMatchingServiceEP12OSDictionary"),
    ("kpi_IOPlatformExpert_getConsoleInfo", "__ZN16IOPlatformExpert14getConsoleInfoEP8PE_Video"),
    ("kpi_IOPlatformExpert_setConsoleInfo", "__ZN16IOPlatformExpert14setConsoleInfoEP8PE_Videoj"),
    ("kpi_IOBootFramebuffer_alloc", "__ZNK17IOBootFramebuffer9MetaClass5allocEv"),
    ("kpi_IOBootFramebuffer_probe", "__ZN17IOBootFramebuffer5probeEP9IOServicePi"),
    ("kpi_IOService_alloc", "__ZNK9IOService9MetaClass5allocEv"),
    ("kpi_IOService_ctor", "__ZN9IOServiceC2EPK11OSMetaClass"),
    ("kpi_IOService_init", "__ZN9IOService4initEP12OSDictionary"),
    ("kpi_IOService_attach", "__ZN9IOService6attachEPS_"),
    ("kpi_IOService_start", "__ZN9IOService5startEPS_"),
    ("kpi_IOService_registerService", "__ZN9IOService15registerServiceEj"),
    ("kpi_IOService_publishResource", "__ZN9IOService15publishResourceEPKcP8OSObject"),
    ("kpi_IORTC_ctor", "__ZN5IORTCC2EPK11OSMetaClass"),
    ("kpi_gMetaClass_IORTC", "__ZN5IORTC10gMetaClassE"),
    ("kpi_vtable_IORTC", "__ZTV5IORTC"),
    ("kpi_IOService_terminate", "__ZN9IOService9terminateEj"),
    ("kpi_IORegistryEntry_setName", "__ZN15IORegistryEntry7setNameEPKcPK15IORegistryPlane"),
    ("kpi_IORegistryEntry_setPropStr", "__ZN15IORegistryEntry11setPropertyEPKcS1_"),
    ("kpi_IORegistryEntry_setPropU64", "__ZN15IORegistryEntry11setPropertyEPKcyj"),
    ("kpi_IORegistryEntry_setPropBool", "__ZN15IORegistryEntry11setPropertyEPKcb"),
    ("kpi_IORegistryEntry_setPropObj", "__ZN15IORegistryEntry11setPropertyEPKcP8OSObject"),
    ("kpi_IORegistryEntry_getRegistryEntryID", "__ZN15IORegistryEntry18getRegistryEntryIDEv"),
    # IOBlockStorageDevice
    ("kpi_IOBlockStorageDevice_ctor", "__ZN20IOBlockStorageDeviceC2EPK11OSMetaClass"),
    ("kpi_IOBlockStorageDevice_init", "__ZN20IOBlockStorageDevice4initEP12OSDictionary"),
    # IOUserClient, IOAccelerator, IOGPU, IOMobileFramebuffer, IOEthernetInterface
    ("kpi_IOUserClient_ctor", "__ZN12IOUserClientC2EPK11OSMetaClass"),
    ("kpi_IOUserClient_initWithTask4", "__ZN12IOUserClient12initWithTaskEP4taskPvjP12OSDictionary"),
    ("kpi_IOUserClient_clientHasPrivilege", "__ZN12IOUserClient18clientHasPrivilegeEPvPKc"),
    ("kpi_IOAccelerator_ctor", "__ZN13IOAcceleratorC2EPK11OSMetaClass"),
    ("kpi_IOGPU_ctor", "__ZN5IOGPUC2EPK11OSMetaClass"),
    ("kpi_IOMobileFramebuffer_ctor", "__ZN19IOMobileFramebufferC2EPK11OSMetaClass"),
    ("kpi_IOMobileFramebufferLegacy_ctor", "__ZN25IOMobileFramebufferLegacyC2EPK11OSMetaClass"),
    ("kpi_IOEthernetInterface_ctor", "__ZN19IOEthernetInterfaceC2EPK11OSMetaClass"),
    # IOSurface
    ("kpi_IOSurfaceRoot_lookupSurface", "__ZN13IOSurfaceRoot13lookupSurfaceEjP4task"),
    ("kpi_IOSurface_getMemoryDescriptor", "__ZNK9IOSurface19getMemoryDescriptorEv"),
    ("kpi_IOSurface_getWidth", "__ZNK9IOSurface8getWidthEv"),
    ("kpi_IOSurface_getHeight", "__ZNK9IOSurface9getHeightEv"),
    ("kpi_IOSurface_getBytesPerRow", "__ZNK9IOSurface14getBytesPerRowEv"),
    ("kpi_IOSurface_getBytesPerElement", "__ZNK9IOSurface18getBytesPerElementEv"),
    ("kpi_IOSurface_getPixelFormat", "__ZNK9IOSurface14getPixelFormatEv"),
    ("kpi_IOSurface_copyValue", "__ZNK9IOSurface9copyValueEPKcPj"),
    ("kpi_IOSurface_getBulkAttachments", "__ZNK9IOSurface18getBulkAttachmentsEP34IOSurfaceColorAndSpatialKeysStructPm"),
    ("kpi_OSMetaClass_getClassName", "__ZNK11OSMetaClass12getClassNameEv"),
    ("kpi_OSString_getCStringNoCopy", "__ZNK8OSString16getCStringNoCopyEv"),
    ("kpi_OSData_getBytesNoCopy", "__ZNK6OSData14getBytesNoCopyEv"),
    ("kpi_OSData_getLength", "__ZNK6OSData9getLengthEv"),
    # IOMemoryDescriptor / IOBufferMemoryDescriptor / IOMemoryMap
    ("kpi_IOMemoryDescriptor_withPhysicalAddress", "__ZN18IOMemoryDescriptor19withPhysicalAddressEyyj"),
    ("kpi_IOMemoryDescriptor_map", "__ZN18IOMemoryDescriptor3mapEj"),
    ("kpi_IOMemoryMap_getVirtualAddress", "__ZN11IOMemoryMap17getVirtualAddressEv"),
    ("kpi_IOBufferMemoryDescriptor_withOptions", "__ZN24IOBufferMemoryDescriptor11withOptionsEjmm"),
    ("kpi_IOBufferMemoryDescriptor_getBytesNoCopy", "__ZN24IOBufferMemoryDescriptor14getBytesNoCopyEv"),
    ("kpi_IOMemoryDescriptor_getDirection", "__ZNK18IOMemoryDescriptor12getDirectionEv"),
    ("kpi_IOMemoryDescriptor_getLength", "__ZNK18IOMemoryDescriptor9getLengthEv"),
    ("kpi_IOMemoryDescriptor_readBytes", "__ZN18IOMemoryDescriptor9readBytesEyPvy"),
    ("kpi_IOMemoryDescriptor_writeBytes", "__ZN18IOMemoryDescriptor10writeBytesEyPKvy"),
    ("kpi_IOGeneralMemoryDescriptor_prepare", "__ZN25IOGeneralMemoryDescriptor7prepareEj"),
    ("kpi_IOGeneralMemoryDescriptor_complete", "__ZN25IOGeneralMemoryDescriptor8completeEj"),
    ("kpi_IOGeneralMemoryDescriptor_getPhysicalSegment", "__ZN25IOGeneralMemoryDescriptor18getPhysicalSegmentEyPyj"),
    # BSD Networking KPI (ifnet, ether, mbuf, bpf) for native Gigabit en0
    ("kpi_ifnet_allocate", "_ifnet_allocate"),
    ("kpi_ifnet_attach", "_ifnet_attach"),
    ("kpi_ifnet_input_extended", "_ifnet_input_extended"),
    ("kpi_ifnet_softc", "_ifnet_softc"),
    ("kpi_ifnet_flags", "_ifnet_flags"),
    ("kpi_ifnet_set_flags", "_ifnet_set_flags"),
    ("kpi_ifnet_set_eflags", "_ifnet_set_eflags"),
    ("kpi_ifnet_set_offload", "_ifnet_set_offload"),
    ("kpi_ifnet_set_mtu", "_ifnet_set_mtu"),
    ("kpi_ifnet_set_addrlen", "_ifnet_set_addrlen"),
    ("kpi_ifnet_set_hdrlen", "_ifnet_set_hdrlen"),
    ("kpi_ifnet_set_baudrate", "_ifnet_set_baudrate"),
    ("kpi_ifnet_set_lladdr", "_ifnet_set_lladdr"),
    ("kpi_ifnet_stat_increment_out", "_ifnet_stat_increment_out"),
    ("kpi_ifnet_link_status_report", "_ifnet_link_status_report"),
    ("kpi_ether_demux", "_ether_demux"),
    ("kpi_ether_frameout", "_ether_frameout"),
    ("kpi_ether_add_proto", "_ether_add_proto"),
    ("kpi_ether_del_proto", "_ether_del_proto"),
    ("kpi_ether_check_multi", "_ether_check_multi"),
    ("kpi_ether_ioctl", "_ether_ioctl"),
    ("kpi_mbuf_allocpacket", "_mbuf_allocpacket"),
    ("kpi_mbuf_freem", "_mbuf_freem"),
    ("kpi_mbuf_data", "_mbuf_data"),
    ("kpi_mbuf_len", "_mbuf_len"),
    ("kpi_mbuf_setlen", "_mbuf_setlen"),
    ("kpi_mbuf_setdata", "_mbuf_setdata"),
    ("kpi_mbuf_data_to_physical", "_mbuf_data_to_physical"),
    ("kpi_mbuf_next", "_mbuf_next"),
    ("kpi_mbuf_setnextpkt", "_mbuf_setnextpkt"),
    ("kpi_mbuf_pkthdr_len", "_mbuf_pkthdr_len"),
    ("kpi_mbuf_pkthdr_setlen", "_mbuf_pkthdr_setlen"),
    ("kpi_mbuf_pkthdr_setrcvif", "_mbuf_pkthdr_setrcvif"),
    ("kpi_mbuf_pkthdr_setheader", "_mbuf_pkthdr_setheader"),
    ("kpi_mbuf_set_csum_performed", "_mbuf_set_csum_performed"),
    ("kpi_mbuf_copydata", "_mbuf_copydata"),
    ("kpi_bpfattach", "_bpfattach"),
    ("kpi_bpf_tap_in", "_bpf_tap_in"),
    ("kpi_bpf_tap_out", "_bpf_tap_out"),
    # IOHIDDevice & OSString/OSNumber KPIs (RP1 USB 3.0 xHCI HID keyboard/mouse)
    ("kpi_OSString_withCString", "__ZN8OSString11withCStringEPKc"),
    ("kpi_OSNumber_withNumber", "__ZN8OSNumber10withNumberEyj"),
    ("kpi_IOHIDDevice_ctor", "__ZN11IOHIDDeviceC2EPK11OSMetaClass"),
    ("kpi_IOHIDDevice_init", "__ZN11IOHIDDevice4initEP12OSDictionary"),
    ("kpi_IOHIDDevice_start", "__ZN11IOHIDDevice5startEP9IOService"),
    ("kpi_IOHIDDevice_handleReport", "__ZN11IOHIDDevice12handleReportEP18IOMemoryDescriptor15IOHIDReportTypej"),
    # IOMobileFramebufferLegacy display driver (iomfb_pi5.cpp)
    ("kpi_IOMobileFramebufferLegacy_init", "__ZN25IOMobileFramebufferLegacy4initEP12OSDictionary"),
    ("kpi_IOMFBLegacy_update_swap_info_state_gated",
     "__ZN25IOMobileFramebufferLegacy28update_swap_info_state_gatedEP18IOMFBSwapIORequest24IOMFBSwapCompletionState"),
    ("kpi_IOMFBLegacy_swap_info_notify_dispatch_gated",
     "__ZN25IOMobileFramebufferLegacy31swap_info_notify_dispatch_gatedEPNS_12SwapInfoBlobE"),
    ("kpi_IOUserClient_sendAsyncResult64WithOptions", "__ZN12IOUserClient28sendAsyncResult64WithOptionsEPyiS0_jj"),
    ("kpi_IOAVVideoTimingElement_withData",
     "__ZN22IOAVVideoTimingElement8withDataEPK19IOAVVideoTimingData16IOAVStandardType23IOAVVideoTimingStandard"),
    ("kpi_IOAVVideoColorElement_withCapabilities",
     "__ZN21IOAVVideoColorElement16withCapabilitiesE16IOAVStandardTypej22IOAVVideoPixelEncoding"
     "26IOAVVideoColorDynamicRange18IOAVVideoColorEOTF20IOAVVideoColorimetrybPK12OSDictionaryS7_S7_PK5OSSet"),
    ("kpi_OSArray_withCapacity", "__ZN7OSArray12withCapacityEj"),
    ("kpi_OSArray_setObject", "__ZN7OSArray9setObjectEPK15OSMetaClassBase"),
    ("kpi_OSDictionary_withCapacity", "__ZN12OSDictionary12withCapacityEj"),
    ("kpi_OSDictionary_setObject", "__ZN12OSDictionary9setObjectEPKcPK15OSMetaClassBase"),
    ("kpi_kOSBooleanTrue", "_kOSBooleanTrue"),
    ("kpi_kOSBooleanFalse", "_kOSBooleanFalse"),
    ("kpi_IOSurface_getLockSeed", "__ZNK9IOSurface11getLockSeedEv"),
    ("kpi_IOSurface_getImageOriginAndExtents", "__ZN9IOSurface24getImageOriginAndExtentsEv"),
    ("kpi_IOMFBLegacy_note_vbl_ISR", "__ZN25IOMobileFramebufferLegacy12note_vbl_ISREj"),
    ("kpi_memcpy", "_memcpy"),
    ("kpi_bzero", "_bzero"),
    # Apple USB stack on RP1 (apple_usb.cpp): wrapped imports, hook return targets, cache control
    ("kpi_IODMACommand_OutputHost64", "__ZN12IODMACommand12OutputHost64EPS_NS_9Segment64EPvj"),
    ("kpi_IODMACommand_prepare", "__ZN12IODMACommand7prepareEyybb"),
    ("kpi_IODMACommand_complete", "__ZN12IODMACommand8completeEbb"),
    ("kpi_IOMemoryDescriptor_getPhysicalAddress", "__ZN18IOMemoryDescriptor18getPhysicalAddressEv"),
    ("kpi_AppleUSBHostDMABufferMemoryDescriptor_inTaskWithOptions",
     "__ZN37AppleUSBHostDMABufferMemoryDescriptor17inTaskWithOptionsEP4taskjmmjP8IOMapper"),
    ("kpi_AppleUSBXHCIPCI_start", "__ZN15AppleUSBXHCIPCI5startEP9IOService"),
    ("kpi_AppleUSBHostDMABufferMemoryDescriptor_getPhysicalSegment",
     "__ZN37AppleUSBHostDMABufferMemoryDescriptor18getPhysicalSegmentEyPyj"),
    ("kpi_AppleVirtualPlatformPCIEInterruptResolver_setDeviceInterrupts",
     "__ZN41AppleVirtualPlatformPCIEInterruptResolver19setDeviceInterruptsEP9IOServicePjj"),
    ("kpi_IOSetProcessorCacheMode", "_IOSetProcessorCacheMode"),
    ("kpi_ml_static_ptovirt", "_ml_static_ptovirt"),
    ("kpi_IOMemoryDescriptor_performOperation", "__ZN18IOMemoryDescriptor16performOperationEjyy"),
    ("kpi_kernel_task", "_kernel_task"),
    # Kernel base vtables & gMetaClass singletons
    ("kpi_vtable_OSMetaClass", "__ZTV11OSMetaClass"),
    ("kpi_vtable_IOService", "__ZTV9IOService"),
    ("kpi_vtable_IOBlockStorageDevice", "__ZTV20IOBlockStorageDevice"),
    ("kpi_vtable_IOUserClient", "__ZTV12IOUserClient"),
    ("kpi_vtable_IOAccelerator", "__ZTV13IOAccelerator"),
    ("kpi_vtable_IOGPU", "__ZTV5IOGPU"),
    ("kpi_vtable_IOMobileFramebuffer", "__ZTV19IOMobileFramebuffer"),
    ("kpi_vtable_IOMobileFramebufferLegacy", "__ZTV25IOMobileFramebufferLegacy"),
    ("kpi_vtable_IOEthernetInterface", "__ZTV19IOEthernetInterface"),
    ("kpi_vtable_IOHIDDevice", "__ZTV11IOHIDDevice"),
    ("kpi_gMetaClass_IOService", "__ZN9IOService10gMetaClassE"),
    ("kpi_gMetaClass_IOBlockStorageDevice", "__ZN20IOBlockStorageDevice10gMetaClassE"),
    ("kpi_gMetaClass_IOUserClient", "__ZN12IOUserClient10gMetaClassE"),
    ("kpi_gMetaClass_IOAccelerator", "__ZN13IOAccelerator10gMetaClassE"),
    ("kpi_gMetaClass_IOGPU", "__ZN5IOGPU10gMetaClassE"),
    ("kpi_gMetaClass_IOBootFramebuffer", "__ZN17IOBootFramebuffer10gMetaClassE"),
    ("kpi_gMetaClass_IOMobileFramebuffer", "__ZN19IOMobileFramebuffer10gMetaClassE"),
    ("kpi_gMetaClass_IOMobileFramebufferLegacy", "__ZN25IOMobileFramebufferLegacy10gMetaClassE"),
    ("kpi_gMetaClass_IOEthernetInterface", "__ZN19IOEthernetInterface10gMetaClassE"),
    ("kpi_gMetaClass_IOHIDDevice", "__ZN11IOHIDDevice10gMetaClassE"),
]


def load_symbols(kc_path: Path) -> tuple[dict[str, int], dict[int, list[str]]]:
    out = subprocess.check_output(["llvm-nm", "-n", str(kc_path)], text=True)
    syms: dict[str, int] = {}
    addr2sym: dict[int, list[str]] = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] != "U":
            try:
                addr = int(parts[0], 16)
            except ValueError:
                continue
            syms[parts[2]] = addr
            addr2sym.setdefault(addr, []).append(parts[2])
    return syms, addr2sym


LC_DYLD_CHAINED_FIXUPS = 0x80000034
DYLD_CHAINED_PTR_ARM64E_KERNEL = 7
DYLD_CHAINED_PTR_64_KERNEL_CACHE = 8


def chained_pointer_format(raw: bytes) -> int | None:
    """Pointer format from LC_DYLD_CHAINED_FIXUPS, or None if the image has no chained fixups."""
    if len(raw) < 32:
        raise RuntimeError("kernelcache too small for a Mach-O header")
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", raw, 0)
    if magic != 0xFEEDFACF:
        raise RuntimeError(f"bad Mach-O magic {magic:#010x} while looking for chained fixups")
    p = 32
    for _ in range(ncmds):
        if p + 8 > len(raw):
            raise RuntimeError("truncated Mach-O load command")
        cmd, size = struct.unpack_from("<2I", raw, p)
        if size < 8 or p + size > len(raw):
            raise RuntimeError("invalid Mach-O load command size")
        if cmd == LC_DYLD_CHAINED_FIXUPS:
            if size < 16:
                raise RuntimeError("short LC_DYLD_CHAINED_FIXUPS command")
            fixups_off, fixups_size = struct.unpack_from("<II", raw, p + 8)
            if fixups_size < 28 or fixups_off + fixups_size > len(raw):
                raise RuntimeError("truncated chained-fixups header")
            starts = fixups_off + struct.unpack_from("<I", raw, fixups_off + 4)[0]
            if starts + 4 > len(raw):
                raise RuntimeError("truncated chained-fixups starts table")
            seg_count = struct.unpack_from("<I", raw, starts)[0]
            formats = set()
            for i in range(seg_count):
                if starts + 8 + i * 4 > len(raw):
                    raise RuntimeError("truncated chained-fixups starts table")
                so = struct.unpack_from("<I", raw, starts + 4 + i * 4)[0]
                if not so:
                    continue
                entry = starts + so
                if entry + 8 > len(raw):
                    raise RuntimeError("truncated dyld_chained_starts_in_segment")
                formats.add(struct.unpack_from("<H", raw, entry + 6)[0])
            if len(formats) != 1:
                raise RuntimeError(f"Expected one chained pointer format, found {sorted(formats)}")
            fmt = formats.pop()
            if fmt not in (DYLD_CHAINED_PTR_ARM64E_KERNEL, DYLD_CHAINED_PTR_64_KERNEL_CACHE):
                raise RuntimeError(f"Unsupported chained pointer format {fmt}")
            return fmt
        p += size
    return None


def decode_chained_ptr(val: int, fmt: int | None) -> int:
    """VA of a chained-fixup rebase (targets are offsets from the kernelcache base); 0 stays 0."""
    if fmt is None or val == 0 or (val >> 40) == 0xFFFFFE:
        return val
    if fmt == DYLD_CHAINED_PTR_64_KERNEL_CACHE:
        cache_level = (val >> 30) & 0x3
        if cache_level != 0:
            raise RuntimeError(f"unsupported chained-pointer cacheLevel={cache_level} (only 0 is decoded)")
        return VIRT_BASE + (val & ((1 << 30) - 1))
    if fmt == DYLD_CHAINED_PTR_ARM64E_KERNEL:
        if val >> 63:  # authenticated rebase: target is a runtime offset
            return VIRT_BASE + (val & 0xFFFFFFFF)
        return VIRT_BASE + (val & ((1 << 43) - 1))
    raise RuntimeError(f"unsupported chained pointer format {fmt}")


def vtable_slots(raw: bytes, base_addr: int, max_slots: int = 560) -> list[int]:
    fmt = chained_pointer_format(raw)
    off = base_addr - VIRT_BASE + 16  # skip offset-to-top + RTTI
    if off < 0:
        raise RuntimeError(f"vtable {base_addr:#x} is below the kernelcache base")
    slots: list[int] = []
    for i in range(max_slots):
        if off + i * 8 + 8 > len(raw):
            raise RuntimeError("vtable extends past the end of the kernelcache")
        raw_val = struct.unpack_from("<Q", raw, off + i * 8)[0]
        if i > 5 and raw_val == 0:
            break
        val = decode_chained_ptr(raw_val, fmt)
        if i > 5 and val < 0xFFFFFE0007000000:
            break
        slots.append(val)
    return slots


def find_slot(slots: list[int], addr2sym: dict[int, list[str]], substr: str) -> int:
    for idx, val in enumerate(slots):
        for name in addr2sym.get(val, ()):
            if substr in name:
                return idx
    raise RuntimeError(f"Could not find vtable slot matching {substr!r}")



def find_slot_exact(slots: list[int], addr2sym: dict[int, list[str]], name: str) -> int:
    for idx, val in enumerate(slots):
        if name in addr2sym.get(val, ()):
            return idx
    raise RuntimeError(f"Could not find vtable slot {name!r}")


def find_clock_initialize_calendar(raw: bytes) -> int:
    """Resolve XNU's unexported void clock_initialize_calendar(void) by locating
    the unique ADRP+ADD reference to the string "clock_initialize_calendar" and
    walking back to its PACIBSP prologue."""
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", raw, 0)
    if magic != 0xFEEDFACF:
        raise RuntimeError("Invalid Mach-O magic while resolving clock_initialize_calendar")
    segs = []
    p = 32
    for _ in range(ncmds):
        cmd, csz = struct.unpack_from("<2I", raw, p)
        if cmd == 0x19:
            sn, va, vs, fo, fs = struct.unpack_from("<16s4Q", raw, p + 8)
            segs.append((va, vs, fo, fs, sn.rstrip(b"\0").decode("latin1")))
        p += csz

    needle = b"clock_initialize_calendar\x00"
    str_off = raw.find(needle)
    if str_off < 0:
        raise RuntimeError("String 'clock_initialize_calendar' not found in kernelcache")
    str_va = None
    for va0, vs, fo, fs, _ in segs:
        if fo <= str_off < fo + fs:
            str_va = va0 + (str_off - fo)
            break
    if str_va is None:
        raise RuntimeError("Failed to map 'clock_initialize_calendar' string offset to VA")

    str_page = str_va & ~0xFFF
    str_pageoff = str_va & 0xFFF
    matches = []
    for va0, vs, fo, fs, sn in segs:
        if "TEXT_EXEC" not in sn:
            continue
        chunk = raw[fo : fo + fs]
        for off in range(0, len(chunk) - 4, 4):
            i0 = struct.unpack_from("<I", chunk, off)[0]
            if (i0 & 0x9F000000) != 0x90000000:
                continue
            rd = i0 & 0x1F
            immhi = (i0 >> 5) & 0x7FFFF
            immlo = (i0 >> 29) & 0x3
            imm = (immhi << 2) | immlo
            if imm & (1 << 20):
                imm -= 1 << 21
            pc = va0 + off
            if ((pc & ~0xFFF) + (imm << 12)) != str_page:
                continue
            i1 = struct.unpack_from("<I", chunk, off + 4)[0]
            if (i1 & 0xFFC00000) == 0x91000000:
                rn = (i1 >> 5) & 0x1F
                imm12 = (i1 >> 10) & 0xFFF
                if rn == rd and imm12 == str_pageoff:
                    for back in range(4, 0x140, 4):
                        if off - back < 0:
                            break
                        w = struct.unpack_from("<I", chunk, off - back)[0]
                        if w == 0xD503237F:
                            matches.append(pc - back)
                            break
    if len(matches) != 1:
        raise RuntimeError(f"Expected 1 clock_initialize_calendar match, found {len(matches)}: {[hex(m) for m in matches]}")
    return matches[0]


SET_SPEC_CALLERS = (
    "__ZN12IODMACommand21initWithSpecificationEPFbPS_NS_9Segment64EPvjEPKNS_14SegmentOptionsEjP8IOMapperS2_",
    "__ZN12IODMACommand24prepareWithSpecificationEPFbPS_NS_9Segment64EPvjEPKNS_14SegmentOptionsEjP8IOMapperyybb",
)


def first_bl_target(raw: bytes, func_va: int, max_bytes: int = 0x100) -> int | None:
    for off in range(0, max_bytes, 4):
        w = struct.unpack_from("<I", raw, func_va - VIRT_BASE + off)[0]
        if (w & 0xFC000000) == 0x94000000:
            imm = w & 0x3FFFFFF
            if imm & (1 << 25):
                imm -= 1 << 26
            return func_va + off + (imm << 2)
    return None


def find_iodmacommand_set_specification(raw: bytes, syms: dict[str, int]) -> int:
    """IODMACommand::setSpecification has no symbol. Both exported SegmentOptions entry points call it
    first; require that they agree."""
    targets = {first_bl_target(raw, syms[name]) for name in SET_SPEC_CALLERS}
    if len(targets) != 1 or None in targets:
        raise RuntimeError(f"IODMACommand::setSpecification not resolved: {targets}")
    target = targets.pop()
    assert target is not None
    return target


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--kc", type=Path, default=Path(os.environ.get("MALUM_KC_REF", "build/work/vma2_arm64.img")))
    ap.add_argument("--synthetic", action="store_true", help="Emit deterministic synthetic KPI stubs/slots for host/CI compile checks without proprietary kernelcache")
    ap.add_argument("--out-dir", type=Path, required=True)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    if args.synthetic:
        # Deterministic synthetic KPI addresses & verified macOS 27.2.1 (26B131) vtable slots
        # so CI and contributors can cross-compile all freestanding C++20 drivers with -Werror
        # without requiring any proprietary Apple kernelcache binary.
        ld_lines = ["/* MALUM_SYNTHETIC_KPI_DO_NOT_DEPLOY — CI/host -Werror verification only */"]
        base_addr = 0xfffffe0007100000
        for idx, (ld_name, _macho_name) in enumerate(REQUIRED_KPIS):
            ld_lines.append(f"PROVIDE({ld_name} = {base_addr + idx * 0x100:#018x});")
        ld_lines.append("PROVIDE(kpi_clock_initialize_calendar = 0xfffffe00071f0000);")
        ld_lines.append("PROVIDE(kpi_IODMACommand_setSpecification = 0xfffffe00071f0100);")
        (args.out_dir / "vma2_kpi_addrs.ld").write_text("\n".join(ld_lines) + "\n")

        synth_slots = [
            ("kVtableSlotsOSMetaClass", 30), ("kVtableSlotsIOService", 272),
            ("kVtableSlotsIOBlockStorageDevice", 326), ("kVtableSlotsIOUserClient", 306),
            ("kVtableSlotsIOAccelerator", 320), ("kVtableSlotsIOGPU", 350),
            ("kVtableSlotsIOMobileFramebuffer", 320), ("kVtableSlotsIOMobileFramebufferLegacy", 330),
            ("kVtableSlotsIOEthernetInterface", 310), ("kVtableSlotsIOHIDDevice", 334),
            ("kSlotDtorD1", 0), ("kSlotDtorD0", 1), ("kSlotGetMetaClass", 7),
            ("kSlotFree", 22), ("kSlotStart", 190), ("kSlotStop", 191),
            ("kSlotNewUserClient5", 244), ("kSlotNewUserClient4", 245),
            ("kSlotMetaClassAlloc", 11), ("kSlotUCExternalMethod", 295),
            ("kSlotUCInitWithTask4", 279), ("kSlotUCClientClose", 285),
            ("kSlotUCClientMemoryForType", 291),
            ("kSlotBlkDoEjectMedia", 283), ("kSlotBlkDoFormatMedia", 284),
            ("kSlotBlkDoGetFormatCapacities", 285), ("kSlotBlkDoLockUnlockMedia", 286),
            ("kSlotBlkDoSynchronizeCache", 287), ("kSlotBlkGetVendorString", 288),
            ("kSlotBlkGetProductString", 289), ("kSlotBlkGetRevisionString", 290),
            ("kSlotBlkGetAdditionalInfo", 291), ("kSlotBlkReportBlockSize", 292),
            ("kSlotBlkReportEjectability", 293), ("kSlotBlkReportLockability", 294),
            ("kSlotBlkReportMaxValidBlock", 295), ("kSlotBlkReportMediaState", 296),
            ("kSlotBlkReportPollRequirements", 297), ("kSlotBlkReportRemovability", 298),
            ("kSlotBlkReportWriteProtection", 299), ("kSlotBlkGetWriteCacheState", 300),
            ("kSlotBlkSetWriteCacheState", 301), ("kSlotBlkDoAsyncReadWrite", 302),
            ("kSlotBlkDoSynchronize", 303),
            ("kSlotEthIsPrimary", 272), ("kSlotEthIsRegistered", 273),
            ("kSlotEthGetController", 274), ("kSlotEthGetNamePrefix", 275),
            ("kSlotEthGetUnitNumber", 276), ("kSlotEthGetIfnet", 277),
            ("kSlotSerializeProperties", 99),
            ("kSlotMfbDisplayWidth", 272), ("kSlotMfbDisplayHeight", 273),
            ("kSlotMfbGetDisplaySize", 274), ("kSlotMfbGetFramebufferId", 275),
            ("kSlotHidNewTransportString", 275), ("kSlotHidNewManufacturerString", 276),
            ("kSlotHidNewProductString", 277), ("kSlotHidNewVendorIDNumber", 278),
            ("kSlotHidNewProductIDNumber", 279), ("kSlotHidNewPrimaryUsageNumber", 282),
            ("kSlotHidNewPrimaryUsagePageNumber", 283), ("kSlotHidNewReportDescriptor", 284),
            ("kSlotHidSetReport", 287), ("kSlotHidSetReportAsync", 298),
            ("kVtableSlotsIORTC", 288),
            ("kSlotRtcGetGMTTimeOfDay", 272), ("kSlotRtcSetGMTTimeOfDay", 273),
            ("kSlotRtcGetUTCTimeOfDay", 274), ("kSlotRtcSetUTCTimeOfDay", 275),
            ("kSlotRtcSetAlarmEnable", 276),
            ("kSlotInitDict", 70),
            ("kSlotGetWorkLoop", 215),
            ("kSlotMfbStartHardware", 409),
            ("kSlotMfbStopHardwareGated", 410),
            ("kSlotMfbSwapBeginGated", 411),
            ("kSlotMfbSwapCompleteGated", 416),
            ("kSlotMfbVerifySwap", 417),
            ("kSlotMfbDoPowerStateChangeGated", 419),
            ("kSlotMfbSetNotifyTagMaskGated", 318),
            ("kSlotMfbSupportedFrameInfo", 320),
            ("kSlotMfbFactoryPortal", 361),
            ("kSlotMfbExecFactoryConfigs", 362),
            ("kSlotMfbSetFrameInfoNotifState", 428),
            ("kSlotMfbDoSwapInfoNotify", 429),
            ("kSlotMfbNotifySwapDone", 462),
            ("kSlotMfbNotifyCrcReady", 463),
            ("kSlotMfbAreTimingsEnabled", 470),
            ("kSlotMfbSwapLayerMap", 472),
            ("kSlotMfbSurfaceLayerMap", 473),
            ("kSlotMfbSurfaceLayerUnmap", 474),
            ("kSlotMfbDropAbortedSwaps", 431),
            ("kSlotMfbDropObsoleteSwaps", 433),
            ("kSlotMfbDropSwap", 434),
            ("kSlotMfbDropNoOpSwaps", 435),
            ("kSlotMfbDropDummySwaps", 436),
            ("kSlotMfbPowerstateNotify", 322),
            ("kSlotMfbGetDotPitch", 294),
            ("kSlotMfbGetProtectionOptions", 301),
            ("kSlotAvTimingSetColorElements", 52),
            ("kSlotMfbSetDigitalOutMode", 291),
            ("kSlotMfbHotPlugNotify", 382),
            ("kSlotMdGetPhysicalSegment", 43), ("kSlotMdGetLength", 62),
        ]
        hpp_lines = [
            "#pragma once",
            "/* MALUM_SYNTHETIC_KPI_DO_NOT_DEPLOY — CI/host -Werror verification only */",
            "#include <stdint.h>",
            "",
            "namespace ravyn::kpi {",
            "inline constexpr bool kMalumSyntheticKpiBuild = true;",
        ]
        for name, val in synth_slots:
            hpp_lines.append(f"inline constexpr uint32_t {name} = {val}u;")
        hpp_lines.append("}  // namespace ravyn::kpi")
        (args.out_dir / "vma2_kpi_slots.hpp").write_text("\n".join(hpp_lines) + "\n")
        print(f"[KPI-GEN] Generated {len(REQUIRED_KPIS)} synthetic KPIs & {len(synth_slots)} vtable slots")
        return

    syms, addr2sym = load_symbols(args.kc)
    raw = args.kc.read_bytes()

    # 1. Emit linker PROVIDE() bindings
    ld_lines = [
        "/* Auto-generated by gen_vma2_kpi.py from vma2_arm64.img -- DO NOT EDIT */",
    ]
    for ld_name, macho_name in REQUIRED_KPIS:
        if macho_name not in syms:
            raise RuntimeError(f"Missing required KPI symbol in {args.kc}: {macho_name}")
        ld_lines.append(f"PROVIDE({ld_name} = {syms[macho_name]:#018x});")
    clk_init_cal = find_clock_initialize_calendar(raw)
    ld_lines.append(f"PROVIDE(kpi_clock_initialize_calendar = {clk_init_cal:#018x});")
    set_spec = find_iodmacommand_set_specification(raw, syms)
    ld_lines.append(f"PROVIDE(kpi_IODMACommand_setSpecification = {set_spec:#018x});")
    (args.out_dir / "vma2_kpi_addrs.ld").write_text("\n".join(ld_lines) + "\n")

    # 2. Compute and verify exact vtable sizes & slot indices
    vt_mc = vtable_slots(raw, syms["__ZTV11OSMetaClass"])
    vt_svc = vtable_slots(raw, syms["__ZTV9IOService"])
    vt_blk = vtable_slots(raw, syms["__ZTV20IOBlockStorageDevice"])
    vt_vblk = vtable_slots(raw, syms["__ZTV29AppleVirtIOBlockStorageDevice"])
    vt_uc = vtable_slots(raw, syms["__ZTV12IOUserClient"])
    vt_acc = vtable_slots(raw, syms["__ZTV13IOAccelerator"])
    vt_gpu = vtable_slots(raw, syms["__ZTV5IOGPU"])
    vt_mfb = vtable_slots(raw, syms["__ZTV19IOMobileFramebuffer"])
    vt_mfbl = vtable_slots(raw, syms["__ZTV25IOMobileFramebufferLegacy"])
    vt_eth = vtable_slots(raw, syms["__ZTV19IOEthernetInterface"])
    vt_hid = vtable_slots(raw, syms["__ZTV11IOHIDDevice"])
    vt_rtc = vtable_slots(raw, syms["__ZTV5IORTC"])
    vt_vrtc = vtable_slots(raw, syms["__ZTV23AppleVirtualPlatformRTC"])
    # Apple's paravirtual display: same slot layout as IOMobileFramebufferLegacy, with the pure virtuals filled in,
    # so every hook a concrete IOMobileFramebufferLegacy driver must provide can be found by name.
    vt_apd = vtable_slots(raw, syms["__ZTV20AppleParavirtDisplay"])
    vt_avt = vtable_slots(raw, syms["__ZTV22IOAVVideoTimingElement"])
    vt_gmd = vtable_slots(raw, syms["__ZTV25IOGeneralMemoryDescriptor"])

    slot_constants: list[tuple[str, int]] = [
        # Vtable slot counts (excluding the 2 header words)
        ("kVtableSlotsOSMetaClass", len(vt_mc)),
        ("kVtableSlotsIOService", len(vt_svc)),
        ("kVtableSlotsIOBlockStorageDevice", len(vt_blk)),
        ("kVtableSlotsIOUserClient", len(vt_uc)),
        ("kVtableSlotsIOAccelerator", len(vt_acc)),
        ("kVtableSlotsIOGPU", len(vt_gpu)),
        ("kVtableSlotsIOMobileFramebuffer", len(vt_mfb)),
        ("kVtableSlotsIOMobileFramebufferLegacy", len(vt_mfbl)),
        ("kVtableSlotsIOEthernetInterface", len(vt_eth)),
        ("kVtableSlotsIOHIDDevice", len(vt_hid)),
        # Common OSObject / IOService slots
        ("kSlotDtorD1", 0),
        ("kSlotDtorD0", 1),
        ("kSlotGetMetaClass", find_slot(vt_svc, addr2sym, "12getMetaClassEv")),
        ("kSlotFree", find_slot(vt_svc, addr2sym, "4freeEv")),
        ("kSlotStart", find_slot(vt_svc, addr2sym, "5startEPS_")),
        ("kSlotStop", find_slot(vt_svc, addr2sym, "4stopEPS_")),
        ("kSlotNewUserClient5", find_slot(vt_svc, addr2sym, "13newUserClientEP4taskPvjP12OSDictionaryPP12IOUserClient")),
        ("kSlotNewUserClient4", find_slot(vt_svc, addr2sym, "13newUserClientEP4taskPvjPP12IOUserClient")),
        # OSMetaClass
        ("kSlotMetaClassAlloc", find_slot(vt_mc, addr2sym, "___cxa_pure_virtual")),
        # IOUserClient
        ("kSlotUCExternalMethod", find_slot(vt_uc, addr2sym, "14externalMethodE")),
        ("kSlotUCInitWithTask4", find_slot(vt_uc, addr2sym, "12initWithTaskEP4taskPvjP12OSDictionary")),
        ("kSlotUCClientClose", find_slot(vt_uc, addr2sym, "11clientCloseEv")),
        ("kSlotUCClientMemoryForType", find_slot(vt_uc, addr2sym, "19clientMemoryForTypeE")),
        # IOBlockStorageDevice (resolved from concrete AppleVirtIOBlockStorageDevice vtable)
        ("kSlotBlkDoEjectMedia", find_slot(vt_vblk, addr2sym, "12doEjectMediaEv")),
        ("kSlotBlkDoFormatMedia", find_slot(vt_vblk, addr2sym, "13doFormatMediaEy")),
        ("kSlotBlkDoGetFormatCapacities", find_slot(vt_vblk, addr2sym, "21doGetFormatCapacitiesEPyj")),
        ("kSlotBlkDoLockUnlockMedia", find_slot(vt_vblk, addr2sym, "17doLockUnlockMediaEb")),
        ("kSlotBlkDoSynchronizeCache", find_slot(vt_vblk, addr2sym, "18doSynchronizeCacheEv")),
        ("kSlotBlkGetVendorString", find_slot(vt_vblk, addr2sym, "15getVendorStringEv")),
        ("kSlotBlkGetProductString", find_slot(vt_vblk, addr2sym, "16getProductStringEv")),
        ("kSlotBlkGetRevisionString", find_slot(vt_vblk, addr2sym, "17getRevisionStringEv")),
        ("kSlotBlkGetAdditionalInfo", find_slot(vt_vblk, addr2sym, "29getAdditionalDeviceInfoStringEv")),
        ("kSlotBlkReportBlockSize", find_slot(vt_vblk, addr2sym, "15reportBlockSizeEPy")),
        ("kSlotBlkReportEjectability", find_slot(vt_vblk, addr2sym, "18reportEjectabilityEPb")),
        ("kSlotBlkReportLockability", find_slot(vt_vblk, addr2sym, "17reportLockabilityEPb")),
        ("kSlotBlkReportMaxValidBlock", find_slot(vt_vblk, addr2sym, "19reportMaxValidBlockEPy")),
        ("kSlotBlkReportMediaState", find_slot(vt_vblk, addr2sym, "16reportMediaStateEPbS0_")),
        ("kSlotBlkReportPollRequirements", find_slot(vt_vblk, addr2sym, "22reportPollRequirementsEPbS0_")),
        ("kSlotBlkReportRemovability", find_slot(vt_vblk, addr2sym, "18reportRemovabilityEPb")),
        ("kSlotBlkReportWriteProtection", find_slot(vt_vblk, addr2sym, "21reportWriteProtectionEPb")),
        ("kSlotBlkGetWriteCacheState", find_slot(vt_vblk, addr2sym, "18getWriteCacheStateEPb")),
        ("kSlotBlkSetWriteCacheState", find_slot(vt_vblk, addr2sym, "18setWriteCacheStateEb")),
        ("kSlotBlkDoAsyncReadWrite", find_slot(vt_vblk, addr2sym, "16doAsyncReadWriteE")),
        ("kSlotBlkDoSynchronize", find_slot(vt_vblk, addr2sym, "13doSynchronizeEyyj")),
        # IOEthernetInterface (for IOTimeSyncClockManager PTP ClockID derivation)
        ("kSlotEthIsPrimary", find_slot(vt_eth, addr2sym, "18isPrimaryInterfaceEv")),
        ("kSlotEthIsRegistered", find_slot(vt_eth, addr2sym, "12isRegisteredEv")),
        ("kSlotEthGetController", find_slot(vt_eth, addr2sym, "13getControllerEv")),
        ("kSlotEthGetNamePrefix", find_slot(vt_eth, addr2sym, "13getNamePrefixEv")),
        ("kSlotEthGetUnitNumber", find_slot(vt_eth, addr2sym, "13getUnitNumberEv")),
        ("kSlotEthGetIfnet", find_slot(vt_eth, addr2sym, "8getIfnetEv")),
        # IORegistryEntry::serializeProperties (same slot in every IORegistryEntry subclass)
        ("kSlotSerializeProperties", find_slot(vt_eth, addr2sym, "19serializePropertiesEP11OSSerialize")),
        # IOMobileFramebufferLegacy display geometry & ID
        ("kSlotMfbDisplayWidth", find_slot(vt_mfbl, addr2sym, "13display_widthEv")),
        ("kSlotMfbDisplayHeight", find_slot(vt_mfbl, addr2sym, "14display_heightEv")),
        # IOHIDDevice metadata & report descriptor slots (RP1 USB 3.0 xHCI HID)
        ("kSlotHidNewTransportString", find_slot(vt_hid, addr2sym, "18newTransportStringEv")),
        ("kSlotHidNewManufacturerString", find_slot(vt_hid, addr2sym, "21newManufacturerStringEv")),
        ("kSlotHidNewProductString", find_slot(vt_hid, addr2sym, "16newProductStringEv")),
        ("kSlotHidNewVendorIDNumber", find_slot(vt_hid, addr2sym, "17newVendorIDNumberEv")),
        ("kSlotHidNewProductIDNumber", find_slot(vt_hid, addr2sym, "18newProductIDNumberEv")),
        ("kSlotHidNewPrimaryUsageNumber", find_slot(vt_hid, addr2sym, "21newPrimaryUsageNumberEv")),
        ("kSlotHidNewPrimaryUsagePageNumber", find_slot(vt_hid, addr2sym, "25newPrimaryUsagePageNumberEv")),
        ("kSlotHidNewReportDescriptor", find_slot(vt_hid, addr2sym, "25newPrimaryUsagePageNumberEv") + 1),
        ("kSlotHidSetReport", find_slot_exact(vt_hid, addr2sym,
                                              "__ZN11IOHIDDevice9setReportEP18IOMemoryDescriptor15IOHIDReportTypej")),
        ("kSlotHidSetReportAsync", find_slot_exact(
            vt_hid, addr2sym,
            "__ZN11IOHIDDevice9setReportEP18IOMemoryDescriptor15IOHIDReportTypejjP15IOHIDCompletion")),
        ("kSlotMfbGetDisplaySize", find_slot(vt_mfbl, addr2sym, "16get_display_sizeEPjS0_")),
        ("kSlotMfbGetFramebufferId", find_slot(vt_mfbl, addr2sym, "18get_framebuffer_idEv")),
        # IORTC (Raspberry Pi 5 DA9091 PMIC hardware RTC)
        ("kVtableSlotsIORTC", len(vt_rtc)),
        ("kSlotRtcGetGMTTimeOfDay", find_slot(vt_vrtc, addr2sym, "15getGMTTimeOfDayEv")),
        ("kSlotRtcSetGMTTimeOfDay", find_slot(vt_vrtc, addr2sym, "15setGMTTimeOfDayEl")),
        ("kSlotRtcGetUTCTimeOfDay", find_slot(vt_rtc, addr2sym, "15getUTCTimeOfDayEPmPj")),
        ("kSlotRtcSetUTCTimeOfDay", find_slot(vt_rtc, addr2sym, "15setUTCTimeOfDayEmj")),
        ("kSlotRtcSetAlarmEnable", find_slot(vt_vrtc, addr2sym, "14setAlarmEnableEj")),
        # IOMobileFramebufferLegacy display driver hooks (iomfb_pi5.cpp)
        ("kSlotInitDict", find_slot(vt_mfbl, addr2sym, "4initEP12OSDictionary")),
        ("kSlotGetWorkLoop", find_slot(vt_mfbl, addr2sym, "11getWorkLoopEv")),
        ("kSlotMfbSetDigitalOutMode", find_slot(vt_mfbl, addr2sym, "20set_digital_out_modeEjj")),
        ("kSlotMfbHotPlugNotify", find_slot(vt_mfbl, addr2sym, "14hotPlug_notifyEy")),
        ("kSlotMfbStartHardware", find_slot(vt_apd, addr2sym, "14start_hardwareEv")),
        ("kSlotMfbStopHardwareGated", find_slot(vt_apd, addr2sym, "19stop_hardware_gatedEv")),
        ("kSlotMfbSwapBeginGated", find_slot(vt_apd, addr2sym, "16swap_begin_gatedEv")),
        ("kSlotMfbSwapCompleteGated", find_slot(vt_apd, addr2sym, "19swap_complete_gatedEv")),
        ("kSlotMfbVerifySwap", find_slot(vt_apd, addr2sym, "11verify_swapEP18IOMFBSwapIORequest")),
        ("kSlotMfbDoPowerStateChangeGated", find_slot(vt_apd, addr2sym, "27do_power_state_change_gatedEv")),
        ("kSlotMfbSetNotifyTagMaskGated", find_slot(vt_apd, addr2sym, "25set_notify_tag_mask_gated")),
        ("kSlotMfbSupportedFrameInfo", find_slot(vt_apd, addr2sym, "20supported_frame_info")),
        ("kSlotMfbFactoryPortal", find_slot(vt_apd, addr2sym, "14factory_portal")),
        ("kSlotMfbExecFactoryConfigs", find_slot(vt_apd, addr2sym, "34executeFactoryConfigurations_gated")),
        ("kSlotMfbSetFrameInfoNotifState", find_slot(vt_apd, addr2sym, "39set_frame_info_notification_state_gated")),
        ("kSlotMfbDoSwapInfoNotify", find_slot(vt_apd, addr2sym, "25do_swap_info_notify_gated")),
        ("kSlotMfbNotifySwapDone", find_slot(vt_apd, addr2sym, "22notify_swap_done_gated")),
        ("kSlotMfbNotifyCrcReady", find_slot(vt_apd, addr2sym, "22notify_crc_ready_gated")),
        ("kSlotMfbAreTimingsEnabled", find_slot(vt_apd, addr2sym, "19are_timings_enabled")),
        ("kSlotMfbSwapLayerMap", find_slot(vt_apd, addr2sym, "14swap_layer_map")),
        ("kSlotMfbSurfaceLayerMap", find_slot(vt_apd, addr2sym, "17surface_layer_map")),
        ("kSlotMfbSurfaceLayerUnmap", find_slot(vt_apd, addr2sym, "19surface_layer_unmap")),
        ("kSlotMfbDropAbortedSwaps", find_slot(vt_apd, addr2sym, "22dropAbortedSwaps_gated")),
        ("kSlotMfbDropObsoleteSwaps", find_slot(vt_apd, addr2sym, "23dropObsoleteSwaps_gated")),
        ("kSlotMfbDropSwap", find_slot(vt_apd, addr2sym, "14dropSwap_gated")),
        ("kSlotMfbDropNoOpSwaps", find_slot(vt_apd, addr2sym, "19dropNoOpSwaps_gated")),
        ("kSlotMfbDropDummySwaps", find_slot(vt_apd, addr2sym, "20dropDummySwaps_gated")),
        ("kSlotMfbPowerstateNotify", find_slot(vt_apd, addr2sym, "17powerstate_notifyEbb")),
        ("kSlotMfbGetDotPitch", find_slot(vt_apd, addr2sym, "13get_dot_pitchEPj")),
        ("kSlotMfbGetProtectionOptions", find_slot(vt_apd, addr2sym, "22get_protection_options")),
        ("kSlotAvTimingSetColorElements", find_slot(vt_avt, addr2sym, "16setColorElementsEP7OSArray")),
        # IOMemoryDescriptor (apple_usb.cpp incoherent-IO walk)
        ("kSlotMdGetPhysicalSegment", find_slot(vt_gmd, addr2sym, "18getPhysicalSegmentEyPyj")),
        ("kSlotMdGetLength", find_slot(vt_gmd, addr2sym, "18IOMemoryDescriptor9getLengthEv")),
    ]

    hpp_lines = [
        "#pragma once",
        "/* Auto-generated by gen_vma2_kpi.py from vma2_arm64.img -- DO NOT EDIT */",
        "#include <stdint.h>",
        "",
        "namespace ravyn::kpi {",
        "inline constexpr bool kMalumSyntheticKpiBuild = false;",
    ]
    for cname, val in slot_constants:
        hpp_lines.append(f"inline constexpr uint32_t {cname} = {val}u;")
    hpp_lines.append("}  // namespace ravyn::kpi")
    (args.out_dir / "vma2_kpi_slots.hpp").write_text("\n".join(hpp_lines) + "\n")

    print(
        f"[KPI-GEN] Resolved {len(REQUIRED_KPIS)} KPIs & {len(slot_constants)} vtable slots "
        f"(OSMetaClass={len(vt_mc)}, IOService={len(vt_svc)}, IOBlockStorageDevice={len(vt_blk)}, "
        f"IOUserClient={len(vt_uc)})"
    )


if __name__ == "__main__":
    main()
