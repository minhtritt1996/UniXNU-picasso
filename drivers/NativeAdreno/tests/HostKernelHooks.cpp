/* SPDX-License-Identifier: MIT */
// Kernel services absent from the host model. Tests can replace these weak defaults.
#include "XnuMemoryFixture.h"
#include "NativeAdrenoMemory.h"
#include "ArmSmmu4KMmio.h"
extern "C" __attribute__((weak)) boolean_t PE_parse_boot_argn(const char *,void *,int) {return 0;}
/* Defined by NativeAdrenoPublish.cpp in the kernel; the hangcheck counters stay zero on the host. */
extern "C" __attribute__((weak)) volatile uint32_t native_adreno_hangcheck[8]{};
/* ArmSmmu4KMmio.c binds real MMIO registers (aarch64 only): no host peer exists, so the wrappers that would call it fail. */
__attribute__((weak)) ArmSmmu4KStatus ArmSmmu4KBindMmio(ArmSmmu4KMmio *,ArmSmmu4KIo *) {return ArmSmmu4KUnsupported;}
__attribute__((weak)) void NativeAdrenoNotePhase(unsigned,size_t) {}
__attribute__((weak)) bool NativeAdrenoPagesUncached(const NativeAdrenoPhysicalSpan *,size_t) {return false;}
/* NativeAdrenoCpu.cpp's cache services: a host has no caches to maintain, so the defaults succeed quietly; a test that
 * counts or fails them defines its own. */
__attribute__((weak)) IOReturn NativeAdrenoQueryCpu4K(NativeAdrenoCpuState *out)
{if(!out)return kIOReturnBadArgument;*out={};return kIOReturnSuccess;}
__attribute__((weak)) IOReturn NativeAdrenoMaintainOwnedPages(void *,size_t,NativeAdrenoCacheOperation) {return kIOReturnSuccess;}
__attribute__((weak)) IOReturn NativeAdrenoMaintainPhysicalPages(uint64_t,size_t,NativeAdrenoCacheOperation) {return kIOReturnSuccess;}
__attribute__((weak)) IOReturn NativeAdrenoSetPagesCacheMode(const NativeAdrenoPhysicalSpan *,size_t,bool) {return kIOReturnSuccess;}
__attribute__((weak)) IOReturn NativeAdrenoReassertWriteCombined(const NativeAdrenoPhysicalSpan *,size_t,uint32_t *) {return kIOReturnSuccess;}
extern "C" __attribute__((weak)) unsigned native_pmap_user_mappings(ppnum_t,void **,uint64_t *,char *) {return 0;}
extern "C" {__attribute__((weak)) volatile uint32_t native_gpu_dcvs[15]{};}
extern "C" __attribute__((weak)) int proc_selfpid() {return 1;}
extern "C" __attribute__((weak)) uint64_t native_adreno_now_us() {return 0;}

extern "C" __attribute__((weak)) void native_gpu_trace_record(uint32_t,uint32_t,const uint64_t *,uint32_t) {}
extern "C" __attribute__((weak)) void native_adreno_submit_rejected(uint32_t,uint32_t,uint32_t,
    uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t) {}
