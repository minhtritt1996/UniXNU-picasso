// SPDX-License-Identifier: BSD-2-Clause-Patent
// Qualcomm SM7250 (lito/picasso) Iris1 / Venus v4 hardware video decoder driver.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/crypto/sha2.h>
#include <mach/kmod.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <sys/proc.h>
#include <sys/codesign.h>
#include <sys/sysctl.h>
#include <sys/errno.h>
#include "FirmwareWindow.h"
#include "PicassoFat.h"
#include "PicassoVenusAbi.h"
#include "PicassoVenusHfi.h"
#include "PicassoVenusSmmu.h"

struct PicassoArcResource { uint32_t address, index, level; };

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void picasso_venus_static_init(void) __asm__("__GLOBAL__sub_I_PicassoVenus.cpp");
void picasso_venus_start(void);
unsigned native_ufs_store_ready(void);
void flush_dcache64(addr64_t addr, unsigned count, int phys);
int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *) __attribute__((weak_import));
int picasso_pas_acquire(void) __attribute__((weak_import));
void picasso_pas_release(bool) __attribute__((weak_import));
int picasso_pas_venus(unsigned, uint64_t, uint64_t) __attribute__((weak_import));
int picasso_rpmh_crypto_ready(void) __attribute__((weak_import));
int picasso_rpmh_adsp_resources(PicassoArcResource *) __attribute__((weak_import));
int picasso_rpmh_active_write(uint32_t, uint32_t) __attribute__((weak_import));
int picasso_scm_video_set_state(uint32_t) __attribute__((weak_import));
int picasso_rpmh_vote_venus_bcms(void) __attribute__((weak_import));
int picasso_scm_video_mem_protect(uint32_t, uint32_t, uint32_t, uint32_t) __attribute__((weak_import));
}

namespace {

constexpr uint64_t kGccBase      = 0x00100000ULL;
constexpr uint64_t kGccBytes     = 0x00100000ULL;
constexpr uint64_t kQfpromBase   = 0x00780000ULL;
constexpr uint64_t kQfpromBytes  = 0x00007000ULL;
constexpr uint64_t kVideoCcBase  = 0x0ab00000ULL;
constexpr uint64_t kVideoCcBytes = 0x00010000ULL;

constexpr uint32_t kMaxDpbBufs       = 24u;
constexpr uint32_t kMaxInternalBufs  = 16u;
constexpr uint32_t kInputStagingSize = 4u * 1024u * 1024u;

struct DevMap {
    IOMemoryMap *map;
    volatile uint8_t *va;
    uint64_t bytes;
};

static bool mapDevice(uint64_t base, uint64_t bytes, DevMap *out) {
    *out = {};
    IODeviceMemory *m = IODeviceMemory::withRange(base, bytes);
    if (!m) return false;
    IOMemoryMap *mm = m->map(kIOMapAnywhere | kIOMapInhibitCache);
    m->release();
    if (!mm || !mm->getVirtualAddress()) {
        if (mm) mm->release();
        return false;
    }
    out->map = mm;
    out->va = reinterpret_cast<volatile uint8_t *>(mm->getVirtualAddress());
    out->bytes = bytes;
    return true;
}

static void unmapDevice(DevMap *m) {
    if (m->map) m->map->release();
    *m = {};
}

static inline uint32_t rd32(const DevMap &m, uint32_t off) {
    return *reinterpret_cast<const volatile uint32_t *>(m.va + off);
}
static inline void wr32(const DevMap &m, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(m.va + off) = val;
}
static inline void wr64(const DevMap &m, uint32_t off, uint64_t val) {
    *reinterpret_cast<volatile uint64_t *>(m.va + off) = val;
}
static inline void dsbSy() {
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static bool pollClear(const DevMap &m, uint32_t off, uint32_t mask, unsigned timeoutUs) {
    for (unsigned i = 0; i < timeoutUs; i += 10u) {
        if ((rd32(m, off) & mask) == 0u) return true;
        IODelay(10);
    }
    return (rd32(m, off) & mask) == 0u;
}
static bool pollSet(const DevMap &m, uint32_t off, uint32_t mask, unsigned timeoutUs) {
    for (unsigned i = 0; i < timeoutUs; i += 10u) {
        if ((rd32(m, off) & mask) == mask) return true;
        IODelay(10);
    }
    return (rd32(m, off) & mask) == mask;
}

// ---- Global hardware state ----
struct DmaBuf {
    IOBufferMemoryDescriptor *desc;
    IOMemoryMap *map;
    uint8_t *va;
    uint32_t bytes;
    uint32_t iova;
    uint32_t pages;
};

struct ReadyFrame {
    uint32_t slotIdx;
    uint32_t filledLen;
    uint32_t width;
    uint32_t height;
    uint32_t cropW;
    uint32_t cropH;
    uint32_t flags;
    uint32_t picType;
    uint64_t ptsUs;
};

struct VenusSession {
    bool     active;
    uint32_t sid;
    uint32_t codec;
    uint32_t hfiCodec;
    uint32_t width;
    uint32_t height;
    uint32_t cropW;
    uint32_t cropH;
    uint32_t maxWidth;
    uint32_t maxHeight;
    uint32_t slotBytes;
    uint32_t opbSlots;
    uint32_t yStride;
    uint32_t yScanlines;
    uint32_t uvOffset;
    uint32_t uvStride;

    DmaBuf   inputBuf;
    DmaBuf   outputBuf;       // holds opbSlots * slotBytes
    bool     opbWithFw[kPicassoVenusMaxOutputSlots];
    bool     opbWithUser[kPicassoVenusMaxOutputSlots];
    bool     opbReadOnly[kPicassoVenusMaxOutputSlots];
    IOMemoryDescriptor *extDesc[kPicassoVenusMaxOutputSlots];
    uint64_t            extTag[kPicassoVenusMaxOutputSlots];
    bool                extBound[kPicassoVenusMaxOutputSlots];

    DmaBuf   dpbBufs[kMaxDpbBufs];
    uint32_t dpbCount;
    bool     dpbWithFw[kMaxDpbBufs];
    bool     dpbReadOnly[kMaxDpbBufs];
    bool     holdingFtbs;

    DmaBuf   persistBufs[4];
    uint32_t persistCount;
    DmaBuf   scratchBufs[kMaxInternalBufs];
    uint32_t scratchTypes[kMaxInternalBufs];
    uint32_t scratchSizes[kMaxInternalBufs];
    uint32_t scratchCount;

    HfiBufferRequirements reqs[13]; // indexed by HFI_BUFFER_* (1..12)
    bool     hasReqs;

    volatile uint32_t sessionInitDone;
    volatile uint32_t sessionInitErr;
    volatile uint32_t loadResDone;
    volatile uint32_t loadResErr;
    volatile uint32_t startDone;
    volatile uint32_t startErr;
    volatile uint32_t stopDone;
    volatile uint32_t relResDone;
    volatile uint32_t relBufDone;
    volatile uint32_t flushDone;
    volatile uint32_t flushErr;
    volatile uint32_t sessionEndDone;
    volatile uint32_t gotPropInfo;
    volatile uint32_t seqChanged;
    volatile uint32_t seqInsufficient;
    volatile uint32_t seqWidth;
    volatile uint32_t seqHeight;
    volatile uint32_t seqDpbMin;
    volatile uint32_t sessionError;

    uint32_t ebdSeq;
    uint32_t inputTagCounter;

    ReadyFrame ready[16];
    uint32_t readyHead;
    uint32_t readyTail;
};

static struct VenusState {
    IOLock *lock;
    DevMap mmio;
    DevMap smmu;
    DevMap gcc;
    DevMap videocc;

    PicassoVenusSmmuPlan smmuPlan;
    DmaBuf l1Tbl, l2Tbl, l3Tbl;
    uint64_t l3Pas[kVenusIovaL2Count];
    uint32_t pageBitmap[kVenusIovaPages / 32u];

    DmaBuf hfiQueue;

    volatile uint32_t ready;
    volatile uint32_t started;
    volatile uint32_t published;
    volatile uint32_t sysInitDone;
    volatile uint32_t sysInitErr;
    volatile uint32_t sysPropDone;
    volatile uint32_t codecsMask;
    volatile uint32_t pllRateMhz;
    volatile uint32_t hwVersion;
    volatile uint32_t hwIrqs;
    volatile uint32_t lastIntrStatus;
    volatile uint32_t sessionsOpened;
    volatile uint32_t framesDecoded;
    volatile uint32_t zeroCopyFrames;
    volatile uint32_t etbCount;
    volatile uint32_t ebdCount;
    volatile uint32_t fbdCount;
    volatile uint32_t smmuFsr;
    volatile int32_t  lastError;
    uint32_t irisDisableMultipipe;
    char fwVersion[128];

    uint32_t msgWakeToken;
    uint32_t msgPkt[3072];
    VenusSession *activeSessions[8];
    uint32_t nextSid;
} gV;

// ---- IOVA Arena Allocator over [0x40000000, 0x60000000) ----
static uint32_t allocIovaPages(uint32_t pages) {
    if (!pages || pages > kVenusIovaPages) return 0u;
    uint32_t run = 0u, start = 0u;
    for (uint32_t i = 0; i < kVenusIovaPages; ++i) {
        if (gV.pageBitmap[i >> 5u] & (1u << (i & 31u))) {
            run = 0u;
            start = i + 1u;
        } else if (++run == pages) {
            for (uint32_t j = start; j < start + pages; ++j)
                gV.pageBitmap[j >> 5u] |= (1u << (j & 31u));
            return kVenusIovaBase + start * 4096u;
        }
    }
    return 0u;
}

static void freeIovaPages(uint32_t iova, uint32_t pages) {
    if (iova < kVenusIovaBase || !pages) return;
    uint32_t start = (iova - kVenusIovaBase) / 4096u;
    for (uint32_t j = 0; j < pages && (start + j) < kVenusIovaPages; ++j) {
        uint32_t idx = start + j;
        gV.pageBitmap[idx >> 5u] &= ~(1u << (idx & 31u));
    }
}

static uint32_t smmuReadCb(void *, unsigned off) { return rd32(gV.smmu, off); }
static void smmuWriteCb(void *, unsigned off, uint32_t v) { wr32(gV.smmu, off, v); dsbSy(); }
static void smmuWrite64Cb(void *, unsigned off, uint64_t v) { wr64(gV.smmu, off, v); dsbSy(); }

static void smmuCheckFault(const char *tag) {
    if (!gV.smmu.va || gV.smmuPlan.error) return;
    uint32_t cb = (gV.smmuPlan.pages + gV.smmuPlan.bank) * 4096u;
    uint32_t fsr = rd32(gV.smmu, cb + 0x58u);
    uint32_t sgfsr = rd32(gV.smmu, 0x48u);
    if ((fsr & 0xc00001feu) || sgfsr) {
        uint64_t far = *reinterpret_cast<const volatile uint64_t *>(gV.smmu.va + cb + 0x60u);
        uint32_t fsynr0 = rd32(gV.smmu, cb + 0x68u);
        uint32_t sid = rd32(gV.smmu, 0x1000u + 0x400u + 4u * gV.smmuPlan.bank) & 0xffffu;
        uint32_t sgfsynr1 = rd32(gV.smmu, 0x54u);
        if (fsr & 0xc00001feu) gV.smmuFsr = fsr;
        IOLog("PICASSO_VENUS smmu-fault where=%s fsr=%x far=%llx fsynr0=%x sid=%x sgfsr=%x sgfsynr1=%x\n",
            tag, fsr, static_cast<unsigned long long>(far), fsynr0, sid, sgfsr, sgfsynr1);
        if (fsr & 0xc00001feu) wr32(gV.smmu, cb + 0x58u, fsr);
        if (sgfsr) wr32(gV.smmu, 0x48u, sgfsr);
        dsbSy();
    }
}

static void cacheCleanInv(const void *ptr, size_t bytes) {
    if (!ptr || !bytes) return;
    dsbSy();
#if defined(__aarch64__)
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr) & ~uintptr_t(63u);
    const uintptr_t end = reinterpret_cast<uintptr_t>(ptr) + bytes;
    for (uintptr_t a = start; a < end; a += 64u)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    dsbSy();
#endif
}

static void dmaFree(DmaBuf *b) {
    if (b->iova && b->pages && gV.l3Tbl.va) {
        uint32_t startPage = (b->iova - kVenusIovaBase) / 4096u;
        auto *l3 = reinterpret_cast<uint64_t *>(gV.l3Tbl.va);
        for (uint32_t i = 0; i < b->pages && (startPage + i) < kVenusIovaPages; ++i)
            l3[startPage + i] = 0ULL;
        cacheCleanInv(&l3[startPage], size_t(b->pages) * sizeof(uint64_t));
        dsbSy();
        if (gV.smmu.va && !gV.smmuPlan.error) {
            (void)picasso_venus_smmu_tlbi(gV.smmuPlan,
                [](unsigned o) -> uint32_t { return rd32(gV.smmu, o); },
                [](unsigned o, uint32_t v) { wr32(gV.smmu, o, v); dsbSy(); });
        }
        freeIovaPages(b->iova, b->pages);
    }
    if (b->map) b->map->release();
    if (b->desc) {
        b->desc->complete();
        b->desc->release();
    }
    *b = {};
}

static bool dmaAllocRaw(uint32_t bytes, bool contiguousBelow36, DmaBuf *out, bool uncachedMap = false) {
    *out = {};
    uint32_t aligned = (bytes + 4095u) & ~4095u;
    if (!aligned) return false;
    IOOptionBits opts = static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryMapperNone);
    if (contiguousBelow36) opts |= static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous);
    IOBufferMemoryDescriptor *desc = contiguousBelow36
        ? IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, opts, aligned, 0x0000000ffffff000ULL)
        : IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, opts, aligned, 4096u);
    if (!desc) return false;
    if (desc->prepare() != kIOReturnSuccess) {
        desc->release();
        return false;
    }
    uint8_t *kVa = static_cast<uint8_t *>(desc->getBytesNoCopy());
    if (!kVa) {
        IOLog("PICASSO_VENUS dma no kVa bytes=%u\n", aligned);
        desc->complete();
        desc->release();
        return false;
    }
    // Zero and clean+invalidate the cacheable kernel alias BEFORE creating any uncached alias or DMA mapping.
    bzero(kVa, aligned);
    cacheCleanInv(kVa, aligned);

    IOMemoryMap *map = nullptr;
    uint8_t *useVa = kVa;
    if (uncachedMap) {
        uint32_t nRanges = 0;
        for (IOByteCount off = 0; off < aligned;) {
            IOByteCount segLen = 0;
            addr64_t pa = desc->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
            if (!pa || (pa & 4095ull) || segLen < 4096u) {
                desc->complete();
                desc->release();
                return false;
            }
            ++nRanges;
            off += (segLen & ~IOByteCount(4095u));
        }
        auto *ranges = nRanges ? static_cast<IOAddressRange *>(IOMalloc(nRanges * sizeof(IOAddressRange))) : nullptr;
        if (!ranges) {
            desc->complete();
            desc->release();
            return false;
        }
        uint32_t idx = 0;
        for (IOByteCount off = 0; off < aligned && idx < nRanges;) {
            IOByteCount segLen = 0;
            addr64_t pa = desc->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
            IOByteCount segAligned = segLen & ~IOByteCount(4095u);
            if (!pa || (pa & 4095ull) || !segAligned) {
                IOFree(ranges, nRanges * sizeof(IOAddressRange));
                desc->complete();
                desc->release();
                return false;
            }
            if (off + segAligned > aligned) segAligned = aligned - off;
            ranges[idx].address = pa;
            ranges[idx].length = segAligned;
            ++idx;
            off += segAligned;
        }
        IOMemoryDescriptor *physDesc =
            IOMemoryDescriptor::withAddressRanges(ranges, idx, kIODirectionInOut, TASK_NULL);
        IOFree(ranges, nRanges * sizeof(IOAddressRange));
        if (physDesc) {
            map = physDesc->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache);
            physDesc->release();
        }
        if (!map || !map->getVirtualAddress() || reinterpret_cast<uint8_t *>(map->getVirtualAddress()) == kVa) {
            IOLog("PICASSO_VENUS dma uncached map failed map=%p va=%llx kVa=%llx\n",
                map, map ? static_cast<unsigned long long>(map->getVirtualAddress()) : 0ULL,
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(kVa)));
            if (map) map->release();
            desc->complete();
            desc->release();
            return false;
        }
        useVa = reinterpret_cast<uint8_t *>(map->getVirtualAddress());
    }
    out->desc = desc;
    out->map = map;
    out->va = useVa;
    out->bytes = aligned;
    return true;
}

static bool dmaAllocMapped(uint32_t bytes, DmaBuf *out, bool uncachedMap = false, bool contiguous = false) {
    if (!dmaAllocRaw(bytes, contiguous, out, uncachedMap)) return false;
    uint32_t pages = out->bytes / 4096u;
    uint32_t iova = allocIovaPages(pages);
    if (!iova) {
        dmaFree(out);
        return false;
    }
    uint32_t startPage = (iova - kVenusIovaBase) / 4096u;
    auto *l3 = reinterpret_cast<uint64_t *>(gV.l3Tbl.va);
    IOByteCount offset = 0;
    uint32_t mappedPages = 0;
    while (offset < out->bytes) {
        IOByteCount segLen = 0;
        addr64_t pa = out->desc->getPhysicalSegment(offset, &segLen, kIOMemoryMapperNone);
        if (!pa || (pa & 4095ull) || pa >= (1ull << 36) || segLen < 4096u) {
            IOLog("PICASSO_VENUS dma bad seg pa=%llx len=%llx off=%llx\n",
                static_cast<unsigned long long>(pa), static_cast<unsigned long long>(segLen),
                static_cast<unsigned long long>(offset));
            for (uint32_t k = 0; k < mappedPages; ++k) l3[startPage + k] = 0ULL;
            cacheCleanInv(&l3[startPage], size_t(pages) * sizeof(uint64_t));
            freeIovaPages(iova, pages);
            out->iova = 0;
            dmaFree(out);
            return false;
        }
        uint32_t segPages = static_cast<uint32_t>(segLen / 4096u);
        for (uint32_t k = 0; k < segPages && mappedPages < pages; ++k, ++mappedPages) {
            l3[startPage + mappedPages] = picasso_venus_smmu_leaf_pte(pa + uint64_t(k) * 4096ULL);
        }
        offset += IOByteCount(segPages) * 4096u;
    }
    cacheCleanInv(&l3[startPage], size_t(pages) * sizeof(uint64_t));
    dsbSy();
    if (picasso_venus_smmu_tlbi(gV.smmuPlan,
            [](unsigned o) -> uint32_t { return rd32(gV.smmu, o); },
            [](unsigned o, uint32_t v) { wr32(gV.smmu, o, v); dsbSy(); }) != 0) {
        IOLog("PICASSO_VENUS smmu tlbi timeout\n");
    }
    out->iova = iova;
    out->pages = pages;
    return true;
}

// ---- IRQ & HFI Queue Engine ----
[[maybe_unused]] static void venusIrqHandler(void *) {
    if (!gV.mmio.va) return;
    uint32_t status = rd32(gV.mmio, kVenusWrapperIntrStatus);
    wr32(gV.mmio, kVenusCpuCsA2hSoftIntClr, 1u);
    wr32(gV.mmio, kVenusWrapperIntrClear, status);
    dsbSy();
    gV.lastIntrStatus = status;
    __atomic_fetch_add(&gV.hwIrqs, 1u, __ATOMIC_RELAXED);
}

static void hfiRingH2a() {
    dsbSy();
    wr32(gV.mmio, kVenusCpuIcSoftInt, kVenusCpuIcSoftIntH2aMask);
    dsbSy();
}

static int hfiSendPkt(const void *pkt) {
    if (!gV.hfiQueue.va || !gV.mmio.va) return -ENODEV;
    smmuCheckFault("before-send");
    int needsIrq = 0;
    int rc = -EAGAIN;
    for (unsigned retry = 0; retry < 50u; ++retry) {
        rc = venus_hfi_queue_write(gV.hfiQueue.va, HFI_Q_ID_CMD, pkt, &needsIrq);
        if (rc == 0) {
            if (needsIrq) hfiRingH2a();
            return 0;
        }
        if (rc != -2) return -EIO;
        IOSleep(1);
    }
    return -ENOSPC;
}

static void hfiSendSessionProp(uint32_t sid, uint32_t ptype, const void *pdata, uint32_t dataBytes) {
    uint8_t buf[256] = {};
    auto *w = reinterpret_cast<uint32_t *>(buf);
    w[0] = 20u + dataBytes;
    w[1] = HFI_CMD_SESSION_SET_PROPERTY;
    w[2] = sid;
    w[3] = 1u;
    w[4] = ptype;
    if (dataBytes && pdata) memcpy(buf + 20u, pdata, dataBytes);
    (void)hfiSendPkt(buf);
}

static void hfiSendSessionCmd(uint32_t sid, uint32_t pktType) {
    HfiCmdSessionHdrPacket pkt = { sizeof(pkt), pktType, sid };
    (void)hfiSendPkt(&pkt);
}

static void hfiSendSessionSetBuf(uint32_t sid, uint32_t bufType, uint32_t bufSize, uint32_t iova) {
    if (bufType == HFI_BUFFER_OUTPUT || bufType == HFI_BUFFER_OUTPUT2) {
        uint32_t outPkt[10] = { 40u, HFI_CMD_SESSION_SET_BUFFERS, sid, bufType, bufSize, 0u, bufSize, 1u, iova, 0u };
        (void)hfiSendPkt(outPkt);
        return;
    }
    uint32_t pkt[9] = { 36u, HFI_CMD_SESSION_SET_BUFFERS, sid, bufType, bufSize, 0u, bufSize, 1u, iova };
    (void)hfiSendPkt(pkt);
}

static int hfiSendFtb(uint32_t sid, uint32_t streamId, uint32_t tag, uint32_t iova, uint32_t allocLen) {
    HfiCmdSessionFtbPacket pkt = {};
    pkt.size = sizeof(pkt);
    pkt.packet_type = HFI_CMD_SESSION_FILL_BUFFER;
    pkt.sid = sid;
    pkt.stream_id = streamId;
    pkt.offset = 0u;
    pkt.alloc_len = allocLen;
    pkt.filled_len = 0u;
    pkt.output_tag = tag;
    pkt.packet_buffer = iova;
    pkt.extra_data_buffer = 0u;
    pkt.rgData[0] = 0u;
    return hfiSendPkt(&pkt);
}

static VenusSession *findSession(uint32_t sid) {
    for (unsigned i = 0; i < 8u; ++i) {
        if (gV.activeSessions[i] && gV.activeSessions[i]->active && gV.activeSessions[i]->sid == sid)
            return gV.activeSessions[i];
    }
    return nullptr;
}

static void drainDbgQueue() {
    uint8_t pkt[1024];
    int txReq = 0;
    while (venus_hfi_queue_read(gV.hfiQueue.va, HFI_Q_ID_DBG, pkt, sizeof(pkt), &txReq) == 0) {
        uint32_t sz = *reinterpret_cast<const uint32_t *>(pkt);
        uint32_t pt = *reinterpret_cast<const uint32_t *>(pkt + 4);
        if (pt == HFI_MSG_SYS_DEBUG && sz >= 24u) {
            uint32_t msgSz = *reinterpret_cast<const uint32_t *>(pkt + 12);
            if (msgSz > 0 && 24u + msgSz <= sz) {
                char msg[256];
                uint32_t n = msgSz < sizeof(msg) - 1u ? msgSz : uint32_t(sizeof(msg) - 1u);
                memcpy(msg, pkt + 24u, n);
                msg[n] = 0;
                for (uint32_t k = 0; k < n; ++k) if (msg[k] == '\n' || msg[k] == '\r') msg[k] = ' ';
                IOLog("PICASSO_VENUS fw-dbg: %.220s\n", msg);
            }
        }
        if (txReq) hfiRingH2a();
    }
}

static void handleMsgSysInitDone(const uint8_t *pkt, uint32_t sz) {
    if (sz < 16u) return;
    const auto *w = reinterpret_cast<const uint32_t *>(pkt);
    gV.sysInitErr = w[2];
    gV.sysInitDone = 1u;
    uint32_t numProps = w[3];
    const uint8_t *p = pkt + 16u;
    uint32_t rem = sz - 16u;
    for (uint32_t idx = 0; idx < numProps && rem >= 4u; ++idx) {
        uint32_t propId = *reinterpret_cast<const uint32_t *>(p);
        p += 4u; rem -= 4u;
        if (propId == HFI_PROPERTY_PARAM_CODEC_SUPPORTED && rem >= 8u) {
            uint32_t dec = *reinterpret_cast<const uint32_t *>(p);
            uint32_t enc = *reinterpret_cast<const uint32_t *>(p + 4u);
            gV.codecsMask = dec;
            IOLog("PICASSO_VENUS sys_init codecs dec=%x enc=%x\n", dec, enc);
            p += 8u; rem -= 8u;
        } else break;
    }
}

static void handleMsgSysPropInfo(const uint8_t *pkt, uint32_t sz) {
    if (sz < 16u) return;
    const auto *w = reinterpret_cast<const uint32_t *>(pkt);
    if (w[2] >= 1u && w[3] == HFI_PROPERTY_SYS_IMAGE_VERSION && sz >= 24u) {
        uint32_t copy = sz - 16u;
        if (copy > sizeof(gV.fwVersion) - 1u) copy = sizeof(gV.fwVersion) - 1u;
        const char *src = reinterpret_cast<const char *>(pkt + 16u);
        unsigned outIdx = 0;
        for (uint32_t i = 0; i < copy && outIdx < sizeof(gV.fwVersion) - 1u; ++i) {
            char c = src[i];
            if (c >= 0x20 && c < 0x7f) gV.fwVersion[outIdx++] = c;
            else if (outIdx && gV.fwVersion[outIdx - 1u] != ' ') gV.fwVersion[outIdx++] = ' ';
        }
        while (outIdx && gV.fwVersion[outIdx - 1u] == ' ') --outIdx;
        gV.fwVersion[outIdx] = 0;
    }
    gV.sysPropDone = 1u;
}

static void handleMsgEventNotify(VenusSession *s, const uint8_t *pkt, uint32_t sz) {
    if (sz < 24u) return;
    const auto *e = reinterpret_cast<const HfiMsgEventNotifyPacket *>(pkt);
    if (e->event_id == HFI_EVENT_SYS_ERROR || e->event_id == HFI_EVENT_SESSION_ERROR) {
        IOLog("PICASSO_VENUS event-error id=%x sid=%x data1=%x data2=%x\n",
            e->event_id, e->sid, e->event_data1, e->event_data2);
        if (s) s->sessionError = e->event_data1 ? e->event_data1 : 1u;
        return;
    }
    if (!s) return;
    if (e->event_id == HFI_EVENT_RELEASE_BUFFER_REFERENCE && sz >= 36u) {
        uint32_t pb = e->rg_ext_event_data[0];
        bool matched = false;
        for (uint32_t i = 0; i < s->dpbCount; ++i) {
            if (s->dpbBufs[i].iova == pb) {
                s->dpbReadOnly[i] = false;
                if (!s->dpbWithFw[i] && s->startDone && !s->stopDone && !s->holdingFtbs) {
                    if (hfiSendFtb(s->sid, 0u, i, s->dpbBufs[i].iova, s->dpbBufs[i].bytes) == 0)
                        s->dpbWithFw[i] = true;
                }
                matched = true;
                break;
            }
        }
        if (!matched && s->slotBytes) {
            for (uint32_t i = 0; i < s->opbSlots; ++i) {
                if (s->outputBuf.iova + i * s->slotBytes == pb) {
                    s->opbReadOnly[i] = false;
                    if (!s->opbWithFw[i] && !s->opbWithUser[i] && s->startDone && !s->stopDone && !s->holdingFtbs) {
                        if (s->outputBuf.va) cacheCleanInv(s->outputBuf.va + i * s->slotBytes, s->slotBytes);
                        if (hfiSendFtb(s->sid, 1u, i, pb, s->slotBytes) == 0)
                            s->opbWithFw[i] = true;
                    }
                    break;
                }
            }
        }
        return;
    }
    if (e->event_id == HFI_EVENT_SESSION_SEQUENCE_CHANGED) {
        uint32_t nw = s->width, nh = s->height, dpbMin = 0u;
        const uint8_t *dp = pkt + 24u;
        uint32_t rem = sz - 24u;
        for (uint32_t k = 0; k < e->event_data2 && rem >= 4u; ++k) {
            uint32_t pid = *reinterpret_cast<const uint32_t *>(dp);
            dp += 4u; rem -= 4u;
            if (pid == HFI_PROPERTY_PARAM_FRAME_SIZE && rem >= 12u) {
                nw = *reinterpret_cast<const uint32_t *>(dp + 4u);
                nh = *reinterpret_cast<const uint32_t *>(dp + 8u);
                dp += 12u; rem -= 12u;
            } else if (pid == HFI_PROPERTY_PARAM_VDEC_DPB_COUNTS_LITO && rem >= 12u) {
                uint32_t maxDpb = *reinterpret_cast<const uint32_t *>(dp + 0u);
                uint32_t maxDec = *reinterpret_cast<const uint32_t *>(dp + 8u);
                dpbMin = maxDec > maxDpb ? maxDec : maxDpb;
                dp += 12u; rem -= 12u;
            } else if (pid == HFI_PROPERTY_PARAM_VDEC_DPB_COUNTS && rem >= 20u) {
                uint32_t maxDpb = *reinterpret_cast<const uint32_t *>(dp + 0u);
                uint32_t fwMin  = *reinterpret_cast<const uint32_t *>(dp + 16u);
                dpbMin = fwMin > maxDpb ? fwMin : maxDpb;
                dp += 20u; rem -= 20u;
            } else if (pid == HFI_PROPERTY_PARAM_PROFILE_LEVEL_CURRENT && rem >= 8u) {
                dp += 8u; rem -= 8u;
            } else if (pid == HFI_PROPERTY_PARAM_VDEC_PIXEL_BITDEPTH && rem >= 8u) {
                dp += 8u; rem -= 8u;
            } else if (pid == HFI_PROPERTY_PARAM_VDEC_PIC_STRUCT && rem >= 4u) {
                dp += 4u; rem -= 4u;
            } else if (pid == HFI_PROPERTY_PARAM_VDEC_COLOUR_SPACE && rem >= 4u) {
                dp += 4u; rem -= 4u;
            } else if (pid == HFI_PROPERTY_CONFIG_VDEC_ENTROPY && rem >= 4u) {
                dp += 4u; rem -= 4u;
            } else if (pid == HFI_PROPERTY_CONFIG_BUFFER_REQUIREMENTS && rem >= sizeof(HfiBufferRequirements)) {
                const auto *br = reinterpret_cast<const HfiBufferRequirements *>(dp);
                if (br->buffer_type >= 1u && br->buffer_type < 13u) s->reqs[br->buffer_type] = *br;
                dp += sizeof(HfiBufferRequirements); rem -= sizeof(HfiBufferRequirements);
            } else if (pid == HFI_INDEX_EXTRADATA_INPUT_CROP && rem >= 28u) {
                uint32_t cw = *reinterpret_cast<const uint32_t *>(dp + 20u);
                uint32_t ch = *reinterpret_cast<const uint32_t *>(dp + 24u);
                if (cw && ch) { s->cropW = cw; s->cropH = ch; }
                dp += 28u; rem -= 28u;
            } else {
                IOLog("PICASSO_VENUS seq-changed unknown pid=%x rem=%u\n", pid, rem);
                break;
            }
        }
        s->seqWidth = nw;
        s->seqHeight = nh;
        s->seqDpbMin = dpbMin;
        s->seqInsufficient = (e->event_data1 == HFI_EVENT_DATA_SEQUENCE_CHANGED_INSUFFICIENT) ? 1u : 0u;
        s->seqChanged = 1u;
        IOLog("PICASSO_VENUS seq-changed sid=%x insuf=%u w=%u h=%u dpbMin=%u\n",
            s->sid, s->seqInsufficient, nw, nh, dpbMin);
    }
}

static void hfiPumpLocked() {
    if (!gV.hfiQueue.va) return;
    drainDbgQueue();
    uint8_t *pkt = reinterpret_cast<uint8_t *>(gV.msgPkt);
    int txReq = 0;
    while (venus_hfi_queue_read(gV.hfiQueue.va, HFI_Q_ID_MSG, pkt, sizeof(gV.msgPkt), &txReq) == 0) {
        const uint32_t sz = *reinterpret_cast<const uint32_t *>(pkt);
        const uint32_t pt = *reinterpret_cast<const uint32_t *>(pkt + 4u);
        const uint32_t sid = sz >= 12u ? *reinterpret_cast<const uint32_t *>(pkt + 8u) : 0u;
        VenusSession *s = sid ? findSession(sid) : nullptr;
        switch (pt) {
        case HFI_MSG_SYS_INIT_DONE:
            handleMsgSysInitDone(pkt, sz);
            break;
        case HFI_MSG_SYS_PROPERTY_INFO:
            handleMsgSysPropInfo(pkt, sz);
            break;
        case HFI_MSG_SYS_SESSION_INIT_DONE:
            if (s && sz >= 16u) {
                s->sessionInitErr = *reinterpret_cast<const uint32_t *>(pkt + 12u);
                s->sessionInitDone = 1u;
            }
            break;
        case HFI_MSG_SYS_SESSION_END_DONE:
            if (s) s->sessionEndDone = 1u;
            break;
        case HFI_MSG_SESSION_LOAD_RESOURCES_DONE:
            if (s && sz >= 16u) {
                s->loadResErr = *reinterpret_cast<const uint32_t *>(pkt + 12u);
                s->loadResDone = 1u;
            }
            break;
        case HFI_MSG_SESSION_START_DONE:
            if (s && sz >= 16u) {
                s->startErr = *reinterpret_cast<const uint32_t *>(pkt + 12u);
                s->startDone = 1u;
            }
            break;
        case HFI_MSG_SESSION_STOP_DONE:
            if (s) s->stopDone = 1u;
            break;
        case HFI_MSG_SESSION_RELEASE_RESOURCES_DONE:
            if (s) s->relResDone = 1u;
            break;
        case HFI_MSG_SESSION_RELEASE_BUFFERS_DONE:
            if (s) s->relBufDone = 1u;
            break;
        case HFI_MSG_SESSION_FLUSH_DONE:
            if (s && sz >= 16u) {
                s->flushErr = *reinterpret_cast<const uint32_t *>(pkt + 12u);
                s->flushDone = 1u;
            }
            break;
        case HFI_MSG_SESSION_PROPERTY_INFO:
            if (s && sz >= 24u) {
                uint32_t propId = *reinterpret_cast<const uint32_t *>(pkt + 16u);
                if (propId == HFI_PROPERTY_CONFIG_BUFFER_REQUIREMENTS) {
                    const uint32_t reqBytes = sz - 20u;
                    const uint32_t cnt = reqBytes / sizeof(HfiBufferRequirements);
                    const auto *br = reinterpret_cast<const HfiBufferRequirements *>(pkt + 20u);
                    for (uint32_t i = 0; i < cnt; ++i) {
                        if (br[i].buffer_type >= 1u && br[i].buffer_type < 13u)
                            s->reqs[br[i].buffer_type] = br[i];
                    }
                    s->hasReqs = true;
                }
                s->gotPropInfo = 1u;
            }
            break;
        case HFI_MSG_EVENT_NOTIFY:
            handleMsgEventNotify(s, pkt, sz);
            break;
        case HFI_MSG_SESSION_EMPTY_BUFFER_DONE:
            __atomic_fetch_add(&gV.ebdCount, 1u, __ATOMIC_RELAXED);
            if (s) ++s->ebdSeq;
            break;
        case HFI_MSG_SESSION_FILL_BUFFER_DONE:
            __atomic_fetch_add(&gV.fbdCount, 1u, __ATOMIC_RELAXED);
            if (s && sz >= sizeof(HfiMsgFbdUncompressedPacket)) {
                const auto *f = reinterpret_cast<const HfiMsgFbdUncompressedPacket *>(pkt);
                if (f->stream_id == 0u) {
                    uint32_t idx = s->dpbCount;
                    if (f->packet_buffer) {
                        for (uint32_t i = 0; i < s->dpbCount; ++i) {
                            if (s->dpbBufs[i].iova == f->packet_buffer) { idx = i; break; }
                        }
                    } else if (f->output_tag < s->dpbCount) {
                        idx = f->output_tag;
                    }
                    if (idx < s->dpbCount) {
                        s->dpbWithFw[idx] = false;
                        s->dpbReadOnly[idx] = (f->flags & HFI_BUFFERFLAG_READONLY) != 0u;
                        if (!s->dpbReadOnly[idx] && s->startDone && !s->stopDone && !s->holdingFtbs) {
                            if (hfiSendFtb(s->sid, 0u, idx, s->dpbBufs[idx].iova, s->dpbBufs[idx].bytes) == 0)
                                s->dpbWithFw[idx] = true;
                        }
                    }
                } else if (f->stream_id == 1u) {
                    uint32_t slot = s->opbSlots;
                    if (s->slotBytes && f->packet_buffer >= s->outputBuf.iova) {
                        uint32_t off = f->packet_buffer - s->outputBuf.iova;
                        if (off < s->opbSlots * s->slotBytes && (off % s->slotBytes) == 0u)
                            slot = off / s->slotBytes;
                    }
                    if (slot >= s->opbSlots && !f->packet_buffer && f->output_tag < s->opbSlots)
                        slot = f->output_tag;
                    if (slot < s->opbSlots) {
                        s->opbWithFw[slot] = false;
                        s->opbReadOnly[slot] = (f->flags & HFI_BUFFERFLAG_READONLY) != 0u;
                        const bool isDrop = (f->flags & 0x20000000u) != 0u;
                        const bool hasData = (f->filled_len > 0u && !isDrop) || ((f->flags & HFI_BUFFERFLAG_EOS) != 0u);
                        if (hasData) {
                            uint32_t nxt = (s->readyTail + 1u) & 15u;
                            if (nxt != s->readyHead) {
                                ReadyFrame &rf = s->ready[s->readyTail];
                                rf.slotIdx = slot;
                                rf.filledLen = f->filled_len;
                                rf.width = f->frame_width ? f->frame_width : s->width;
                                rf.height = f->frame_height ? f->frame_height : s->height;
                                rf.cropW = s->cropW ? s->cropW : rf.width;
                                rf.cropH = s->cropH ? s->cropH : rf.height;
                                rf.flags = 0u;
                                if (f->flags & HFI_BUFFERFLAG_EOS) rf.flags |= kPicassoVenusFlagEos;
                                if (f->flags & HFI_BUFFERFLAG_DATACORRUPT) rf.flags |= kPicassoVenusFlagCorrupt;
                                rf.picType = f->picture_type;
                                rf.ptsUs = (uint64_t(f->time_stamp_hi) << 32) | f->time_stamp_lo;
                                s->readyTail = nxt;
                                s->opbWithUser[slot] = true;
                                if (f->filled_len && !(f->flags & HFI_BUFFERFLAG_EOS))
                                    __atomic_fetch_add(&gV.framesDecoded, 1u, __ATOMIC_RELAXED);
                            } else if (!s->opbReadOnly[slot] && s->startDone && !s->stopDone && !s->holdingFtbs) {
                                if (hfiSendFtb(s->sid, 1u, slot, s->outputBuf.iova + slot * s->slotBytes, s->slotBytes) == 0)
                                    s->opbWithFw[slot] = true;
                            }
                        } else if (!s->opbReadOnly[slot] && s->startDone && !s->stopDone && !s->holdingFtbs) {
                            if (hfiSendFtb(s->sid, 1u, slot, s->outputBuf.iova + slot * s->slotBytes, s->slotBytes) == 0)
                                s->opbWithFw[slot] = true;
                        }
                    }
                }
            }
            break;
        default:
            break;
        }
        if (txReq) hfiRingH2a();
    }
    drainDbgQueue();
}

static bool waitCondLocked(volatile uint32_t *flag, unsigned timeoutMs, VenusSession *s = nullptr) {
    uint64_t deadline;
    clock_interval_to_deadline(timeoutMs, kMillisecondScale, &deadline);
    for (;;) {
        hfiPumpLocked();
        if (*flag) return true;
        if (s && s->sessionError) return false;
        if (mach_absolute_time() >= deadline) break;
        IOLockUnlock(gV.lock);
        IOSleep(1);
        IOLockLock(gV.lock);
    }
    hfiPumpLocked();
    return (*flag != 0u);
}

// ---- Hardware Power, Clocks, PLL, GDSC & Firmware Boot ----
static bool enableCbcr(const DevMap &m, uint32_t off, const char *name,
                       bool allowHwcg = false, bool allowVoted = false, bool retainMem = false) {
    if (retainMem) {
        wr32(m, off, rd32(m, off) | (1u << 13) | (1u << 14));
        dsbSy();
    }
    wr32(m, off, rd32(m, off) | 1u);
    dsbSy();
    uint32_t val = rd32(m, off);
    if (allowHwcg && (val & 2u) != 0u) {
        IOLog("PICASSO_VENUS clk-hwcg %s off=%x val=%x\n", name, off, val);
        return true;
    }
    if (!pollClear(m, off, 1u << 31, 50000u)) {
        val = rd32(m, off);
        if (allowVoted) {
            IOLog("PICASSO_VENUS clk-voted-wait %s off=%x val=%x\n", name, off, val);
            return true;
        }
        IOLog("PICASSO_VENUS clk-timeout %s off=%x val=%x\n", name, off, val);
        return false;
    }
    return true;
}

static bool setRcg2(const DevMap &m, uint32_t cmdOff, uint32_t cfgVal, const char *name) {
    wr32(m, cmdOff + 4u, cfgVal);
    dsbSy();
    wr32(m, cmdOff, rd32(m, cmdOff) | 1u);
    dsbSy();
    if (!pollClear(m, cmdOff, 1u, 50000u)) {
        IOLog("PICASSO_VENUS rcg-timeout %s cmd=%x val=%x\n", name, cmdOff, rd32(m, cmdOff));
        return false;
    }
    return true;
}

static bool enableGdsc(const DevMap &m, uint32_t off, const char *name) {
    uint32_t v = rd32(m, off);
    if (v & 2u) {
        wr32(m, off, v & ~2u);
        dsbSy();
    }
    wr32(m, off, rd32(m, off) & ~1u);
    dsbSy();
    if (!pollSet(m, off, 1u << 31, 50000u)) {
        IOLog("PICASSO_VENUS gdsc-timeout %s off=%x val=%x\n", name, off, rd32(m, off));
        return false;
    }
    return true;
}

static int initClocksAndPower() {
    DevMap qf = {};
    uint32_t irisFuse = 0;
    if (mapDevice(kQfpromBase, kQfpromBytes, &qf)) {
        irisFuse = rd32(qf, 0x6008u);
        unmapDevice(&qf);
    }
    gV.irisDisableMultipipe = (irisFuse >> 21) & 1u;
    const uint32_t irisDisableFmax = (irisFuse >> 27) & 1u;
    const uint32_t pllL = gV.irisDisableMultipipe ? 0x14u : 0x19u;
    gV.pllRateMhz = (pllL * 19200000u) / 2000000u; // RCG div 2 => 240 or 192 MHz

    if (!mapDevice(kGccBase, kGccBytes, &gV.gcc) || !mapDevice(kVideoCcBase, kVideoCcBytes, &gV.videocc))
        return -ENOMEM;

    const uint32_t tbuSf0 = rd32(gV.gcc, 0x7d054u);
    uint32_t ahb = rd32(gV.gcc, 0xb004u);
    if (ahb & 2u) {
        wr32(gV.gcc, 0xb004u, (ahb & ~2u) | 1u);
        dsbSy();
    }
    if (!enableCbcr(gV.gcc, 0xb004u, "gcc_video_ahb", /*allowHwcg=*/true)) {
        return -EIO;
    }
    bool axiLate = !enableCbcr(gV.gcc, 0xb080u, "gcc_video_axi", /*allowHwcg=*/false, /*allowVoted=*/true);

    // Configure & calibrate VIDEO_PLL0 (Lucid Alpha PLL at VideoCC + 0x42c)
    constexpr uint32_t P = 0x42cu;
    const bool alreadyOn = ((rd32(gV.videocc, P + 0x38u) & 1u) != 0u) && ((rd32(gV.videocc, P) & 1u) != 0u);
    if (!alreadyOn) {
        wr32(gV.videocc, P + 0x04u, pllL);
        wr32(gV.videocc, P + 0x08u, 0x44u);
        wr32(gV.videocc, P + 0x40u, 0u);
        wr32(gV.videocc, P + 0x18u, 0x20485699u);
        wr32(gV.videocc, P + 0x1cu, 0x00002261u);
        wr32(gV.videocc, P + 0x20u, 0x329a699cu);
        wr32(gV.videocc, P + 0x0cu, 0x00000001u);
        wr32(gV.videocc, P + 0x10u, 0x00000805u);
        wr32(gV.videocc, P + 0x14u, 0u);
        wr32(gV.videocc, P + 0x2cu, 0x01800000u);
        dsbSy();

        uint32_t mode = rd32(gV.videocc, P);
        mode = (mode | (1u << 23)) & ~1u;
        wr32(gV.videocc, P, mode);
        wr32(gV.videocc, P + 0x38u, 0u);
        dsbSy();
        wr32(gV.videocc, P, mode | (1u << 2));
        dsbSy();
        wr32(gV.videocc, P + 0x38u, 1u);
        dsbSy();
        if (!pollSet(gV.videocc, P, 1u << 31, 50000u)) {
            IOLog("PICASSO_VENUS pll-lock timeout mode=%x status=%x\n",
                rd32(gV.videocc, P), rd32(gV.videocc, P + 0x30u));
            return -ETIMEDOUT;
        }
        wr32(gV.videocc, P + 0x0cu, rd32(gV.videocc, P + 0x0cu) | 0x7u);
        wr32(gV.videocc, P, rd32(gV.videocc, P) | 1u);
        dsbSy();
    }

    if (!setRcg2(gV.videocc, 0x7f0u, (1u << 8) | 3u, "iris_clk_src")) {
        return -EIO;
    }

    if ((rd32(gV.videocc, 0x980u) & (1u << 31)) != 0u) {
        if (!enableCbcr(gV.videocc, 0x980u, "video_cc_xo")) return -EIO;
    }

    if (!enableGdsc(gV.videocc, 0x814u, "mvsc_gdsc") ||
        !enableGdsc(gV.videocc, 0x874u, "mvs0_gdsc") ||
        !enableGdsc(gV.videocc, 0x8b4u, "mvs1_gdsc")) {
        return -EIO;
    }
    if (axiLate && !enableCbcr(gV.gcc, 0xb080u, "gcc_video_axi")) {
        return -EIO;
    }

    static const struct { uint32_t off; const char *name; bool allowVoted; } branches[] = {
        {0x9ccu, "mvsc_ctl_axi", false}, {0x9ecu, "mvs0_axi", false}, {0xa0cu, "mvs1_axi", false},
        {0x850u, "mvsc_core", false}, {0x890u, "mvs0_core", true}, {0x8d0u, "mvs1_core", true},
        {0xa6cu, "venus_ahb", false},
    };
    for (const auto &b : branches) {
        if (!enableCbcr(gV.videocc, b.off, b.name, /*allowHwcg=*/false, b.allowVoted, /*retainMem=*/false)) return -EIO;
    }

    IOLog("PICASSO_VENUS clocks ready fuse=%x mp_dis=%u fmax_dis=%u pll_mode=%x rate_mhz=%u tbu_sf0=%x\n",
        irisFuse, gV.irisDisableMultipipe, irisDisableFmax, rd32(gV.videocc, P), gV.pllRateMhz, tbuSf0);
    return 0;
}

static int initSmmu() {
    if (!mapDevice(kVenusSmmuBase, kVenusSmmuBytes, &gV.smmu)) return -ENOMEM;
    gV.smmuPlan = picasso_venus_smmu_plan([](unsigned off) -> uint32_t { return rd32(gV.smmu, off); });
    if (gV.smmuPlan.error) {
        IOLog("PICASSO_VENUS smmu plan error=%d phase=%s reg=%x val=%x\n",
            gV.smmuPlan.error, gV.smmuPlan.phase, gV.smmuPlan.conflictReg, gV.smmuPlan.conflictVal);
        return gV.smmuPlan.error;
    }
    if (!dmaAllocRaw(4096u, true, &gV.l1Tbl) ||
        !dmaAllocRaw(4096u, true, &gV.l2Tbl) ||
        !dmaAllocRaw(kVenusIovaL2Count * 4096u, false, &gV.l3Tbl)) {
        return -ENOMEM;
    }
    IOByteCount l1Seg = 0, l2Seg = 0;
    uint64_t l1Pa = gV.l1Tbl.desc->getPhysicalSegment(0, &l1Seg, kIOMemoryMapperNone);
    uint64_t l2Pa = gV.l2Tbl.desc->getPhysicalSegment(0, &l2Seg, kIOMemoryMapperNone);
    for (uint32_t i = 0; i < kVenusIovaL2Count; ++i) {
        IOByteCount l3Seg = 0;
        uint64_t pa = gV.l3Tbl.desc->getPhysicalSegment(IOByteCount(i) * 4096u, &l3Seg, kIOMemoryMapperNone);
        if (!pa || l3Seg < 4096u) return -EIO;
        gV.l3Pas[i] = pa;
    }
    int e = picasso_venus_smmu_init_tables(
        reinterpret_cast<uint64_t *>(gV.l1Tbl.va), l1Pa,
        reinterpret_cast<uint64_t *>(gV.l2Tbl.va), l2Pa,
        reinterpret_cast<uint64_t *>(gV.l3Tbl.va), gV.l3Pas, kVenusIovaL2Count);
    if (e) return e;
    cacheCleanInv(gV.l1Tbl.va, 4096u);
    cacheCleanInv(gV.l2Tbl.va, 4096u);
    cacheCleanInv(gV.l3Tbl.va, size_t(kVenusIovaL2Count) * 4096u);
    dsbSy();
    e = picasso_venus_smmu_program(gV.smmuPlan, l1Pa,
        [](unsigned o) -> uint32_t { return smmuReadCb(nullptr, o); },
        [](unsigned o, uint32_t v) { smmuWriteCb(nullptr, o, v); },
        [](unsigned o, uint64_t v) { smmuWrite64Cb(nullptr, o, v); });
    if (e) {
        IOLog("PICASSO_VENUS smmu program error=%d phase=%s\n", e, gV.smmuPlan.phase);
        return e;
    }
    IOLog("PICASSO_VENUS smmu active slots=%u/%u bank=%u asid=%x iova=%x+%x\n",
        gV.smmuPlan.slot[0], gV.smmuPlan.slot[1], gV.smmuPlan.bank, gV.smmuPlan.asid,
        kVenusIovaBase, kVenusIovaSpan);
    return 0;
}

static int bootVenusFirmware() {
    const auto *args = reinterpret_cast<const boot_args *>(PE_state.bootArgs);
    if (!args || args->physBase < 0x8c000000ULL || !args->memSize) return -EBUSY;
    if (!picasso_pas_acquire || !picasso_pas_release || !picasso_pas_venus || !picasso_rpmh_crypto_ready)
        return -ENODEV;

    // 1. Open UFS modem FAT16 and read venus.mdt + load segments
    struct FatCtx {
        UfsFirmwareWindow win;
        FatVolume vol;
        uint8_t bounce[4096], scratch[65536];
        uint8_t mdt[kVenusMdtMaxSize];
        uint32_t mdtSize;
        uint8_t seen[8192];
    };
    auto *fc = static_cast<FatCtx *>(IOMalloc(sizeof(FatCtx)));
    if (!fc) return -ENOMEM;
    bzero(fc, sizeof(*fc));
    int e = native_ufs_modem_open(&fc->win, fc->scratch, sizeof(fc->scratch));
    if (e) { IOFree(fc, sizeof(FatCtx)); return e; }
    uint64_t partBytes = (fc->win.last - fc->win.first + 1u) * 4096ULL;
    auto fatRead = [](void *ctx, uint64_t at, void *to, size_t len) -> int {
        auto *c = static_cast<FatCtx *>(ctx);
        auto *out = static_cast<uint8_t *>(to);
        while (len) {
            uint32_t take = len > 65536u ? 65536u : static_cast<uint32_t>(len);
            if (native_ufs_modem_read(&c->win, at, out, take, c->bounce)) return -1;
            at += take; out += take; len -= take;
        }
        return 0;
    };
    e = picasso_fat_mount(&fc->vol, partBytes, fatRead, fc);
    FatFile mdtFile = {};
    if (!e) e = picasso_fat_open(&fc->vol, "image/venus.mdt", &mdtFile);
    if (!e) e = picasso_fat_validate(&fc->vol, &mdtFile, fc->seen);
    if (!e && (mdtFile.size < 52u || mdtFile.size > kVenusMdtMaxSize)) e = -EFBIG;
    if (!e) {
        e = picasso_fat_read(&fc->vol, &mdtFile, 0, fc->mdt, mdtFile.size);
        fc->mdtSize = mdtFile.size;
    }
    VenusLoadPlan plan = {};
    if (!e) e = picasso_venus_plan_elf(fc->mdt, fc->mdtSize, kVenusCarveoutSize, &plan);
    if (e) {
        IOLog("PICASSO_VENUS firmware mdt error=%d mdt_sz=%u\n", e, fc->mdtSize);
        IOFree(fc, sizeof(FatCtx));
        return e;
    }
    IOLog("PICASSO_VENUS firmware entry=%x min=%x end=%x segs=%u mdt=%u\n",
        plan.entry, plan.minPaddr, plan.endPaddr, plan.segCount, fc->mdtSize);

    // 2. Map PIL regions
    DevMap meta = {}, mem = {};
    if (!mapDevice(kVenusMdtBase, kVenusMdtMaxSize, &meta) || !mapDevice(kVenusCarveoutBase, kVenusCarveoutSize, &mem)) {
        unmapDevice(&meta); unmapDevice(&mem); IOFree(fc, sizeof(FatCtx));
        return -ENOMEM;
    }

    // 3. Serialize with shared PIL owner (waits until ADSP finishes boot + votes cx.lvl/crypto)
    if (picasso_pas_acquire() != 0) {
        unmapDevice(&meta); unmapDevice(&mem); IOFree(fc, sizeof(FatCtx));
        return -EBUSY;
    }
    bool uncertain = false;
    e = picasso_rpmh_crypto_ready();
    if (!e) {
        for (uint32_t i = 0; i < kVenusMdtMaxSize; ++i)
            meta.va[i] = (i < fc->mdtSize) ? fc->mdt[i] : 0u;
        dsbSy();
        e = picasso_pas_venus(1u, kVenusMdtBase, 0u);
    }
    if (!e) e = picasso_pas_venus(2u, kVenusCarveoutBase, kVenusCarveoutSize);
    if (!e) {
        auto *cw = reinterpret_cast<volatile uint32_t *>(mem.va);
        for (uint32_t idx = 0; idx < (kVenusCarveoutSize >> 2u); ++idx) cw[idx] = 0u;
        dsbSy();
        for (uint32_t i = 0; i < plan.segCount && !e; ++i) {
            const auto &s = plan.segs[i];
            if (s.filesz) {
                char segPath[32];
                snprintf(segPath, sizeof(segPath), "image/venus.b%02u", s.phdrIndex);
                FatFile sf = {};
                e = picasso_fat_open(&fc->vol, segPath, &sf);
                if (!e) e = picasso_fat_validate(&fc->vol, &sf, fc->seen);
                if (!e && sf.size < s.filesz) e = -EIO;
                uint32_t at = 0;
                while (!e && at < s.filesz) {
                    uint32_t n = s.filesz - at;
                    if (n > sizeof(fc->scratch)) n = sizeof(fc->scratch);
                    e = picasso_fat_read(&fc->vol, &sf, at, fc->scratch, n);
                    if (!e) {
                        for (uint32_t j = 0; j < n; ++j)
                            mem.va[s.relOffset + at + j] = fc->scratch[j];
                        at += n;
                    }
                }
            }
            if (!e && s.memsz > s.filesz) {
                uint32_t zeroLen = s.memsz - s.filesz;
                for (uint32_t j = 0; j < zeroLen; ++j)
                    mem.va[s.relOffset + s.filesz + j] = 0u;
            }
        }
        dsbSy();
    }
    if (!e) {
        e = picasso_pas_venus(5u, 0u, 0u);
        if (e == -115) uncertain = true;
    }
    picasso_pas_release(uncertain);
    unmapDevice(&meta);
    unmapDevice(&mem);
    IOFree(fc, sizeof(FatCtx));
    return e;
}

static void logSfrTail() {
    if (!gV.hfiQueue.va) return;
    const auto *sfr = reinterpret_cast<const volatile uint8_t *>(gV.hfiQueue.va + kVenusSfrOffset);
    char msg[200];
    unsigned out = 0;
    for (uint32_t i = 4u; i < kVenusSfrSize && out < sizeof(msg) - 1u; ++i) {
        uint8_t c = sfr[i];
        if (c == 0u) break;
        if (c >= 0x20u && c < 0x7fu) msg[out++] = char(c);
        else if (out && msg[out - 1u] != ' ') msg[out++] = ' ';
    }
    msg[out] = 0;
    if (out) IOLog("PICASSO_VENUS sfr=\"%s\"\n", msg);
}

static int prepareIris1BeforePas() {
    if (!mapDevice(kVenusMmioBase, kVenusMmioSize, &gV.mmio)) return -ENOMEM;
    uint32_t preHwVer = rd32(gV.mmio, kVenusWrapperHwVersion);
    uint32_t preImask = rd32(gV.mmio, kVenusWrapperIntrMask);
    IOLog("PICASSO_VENUS pre_pas hw_ver=%x imask=%x cpu_status=%x\n",
        preHwVer, preImask, rd32(gV.mmio, kVenusWrapperCpuStatus));
    wr32(gV.mmio, kVenusWrapperCpuCgcDis, 0u);
    wr32(gV.mmio, kVenusWrapperCpuClkConfig, 0u);
    dsbSy();
    return 0;
}

static int bootIris1Controller() {
    if (!gV.mmio.va && !mapDevice(kVenusMmioBase, kVenusMmioSize, &gV.mmio)) return -ENOMEM;
    bool hfiContig = dmaAllocMapped(kVenusSharedQSize, &gV.hfiQueue, /*uncachedMap=*/true, /*contiguous=*/true);
    if (!hfiContig && !dmaAllocMapped(kVenusSharedQSize, &gV.hfiQueue, /*uncachedMap=*/true, /*contiguous=*/false))
        return -ENOMEM;
    venus_hfi_init_queues(gV.hfiQueue.va, gV.hfiQueue.iova);
    dsbSy();
    uint8_t *kVa0 = static_cast<uint8_t *>(gV.hfiQueue.desc->getBytesNoCopy());
    const volatile auto *kw = reinterpret_cast<const volatile uint32_t *>(kVa0);
    {
        uint32_t startPg = (gV.hfiQueue.iova - kVenusIovaBase) / 4096u;
        const auto *l3 = reinterpret_cast<const uint64_t *>(gV.l3Tbl.va);
        const volatile auto *qw = reinterpret_cast<const volatile uint32_t *>(gV.hfiQueue.va);
        cacheCleanInv(kVa0, 4096u);
        IOLog("PICASSO_VENUS hfi_map iova=%x pages=%u contig=%u pte0=%llx pteLast=%llx qtbl1=%x qtbl2=%x qh0_1=%x qh0_3=%x kva=(%x,%x) uniq=%u\n",
            gV.hfiQueue.iova, gV.hfiQueue.pages, hfiContig ? 1u : 0u,
            static_cast<unsigned long long>(l3[startPg]),
            static_cast<unsigned long long>(l3[startPg + gV.hfiQueue.pages - 1u]),
            qw[1], qw[2],
            qw[sizeof(HfiQueueTableHeader) / 4u + 1u], qw[sizeof(HfiQueueTableHeader) / 4u + 3u],
            kw[1], kw[sizeof(HfiQueueTableHeader) / 4u + 1u],
            gV.hfiQueue.va != kVa0 ? 1u : 0u);
    }

    const uint32_t qIova = gV.hfiQueue.iova;
    const uint32_t sfrIova = qIova + kVenusSfrOffset;
    wr32(gV.mmio, kVenusCpuCsUcRegionAddr, qIova);
    wr32(gV.mmio, kVenusCpuCsUcRegionSize, kVenusSharedQSize);
    wr32(gV.mmio, kVenusCpuCsQtblAddr, qIova);
    wr32(gV.mmio, kVenusCpuCsQtblInfo, 1u);
    wr32(gV.mmio, kVenusCpuCsSfrAddr, sfrIova);
    wr32(gV.mmio, kVenusCpuCsHfiDspQtblAddr, qIova);
    wr32(gV.mmio, kVenusCpuCsHfiDspUcAddr, qIova);
    wr32(gV.mmio, kVenusCpuCsHfiDspUcSize, kVenusSharedQSize);
    dsbSy();

    const uint32_t rbUc = rd32(gV.mmio, kVenusCpuCsUcRegionAddr);
    const uint32_t rbQtbl = rd32(gV.mmio, kVenusCpuCsQtblAddr);
    const uint32_t rbQinfo = rd32(gV.mmio, kVenusCpuCsQtblInfo);
    const uint32_t rbUcsz = rd32(gV.mmio, kVenusCpuCsUcRegionSize);

    // Boot ARM9 firmware controller (try video-only BIT(0) first, fall back to BIT(0)|BIT(1)).
    wr32(gV.mmio, kVenusCpuCsCtrlInit, 0x1u);
    dsbSy();
    uint32_t ctrlSt = 0;
    for (unsigned n = 0; n < 2000u; ++n) {
        ctrlSt = rd32(gV.mmio, kVenusCpuCsCtrlStatus);
        if (ctrlSt) break;
        IODelay(100);
    }
    if (!ctrlSt) {
        wr32(gV.mmio, kVenusCpuCsCtrlInit, 0x3u);
        dsbSy();
        for (unsigned n = 0; n < 2000u; ++n) {
            ctrlSt = rd32(gV.mmio, kVenusCpuCsCtrlStatus);
            if (ctrlSt) break;
            IODelay(100);
        }
    }
    gV.hwVersion = rd32(gV.mmio, kVenusWrapperHwVersion);
    uint32_t fwVerReg = rd32(gV.mmio, kVenusCpuCsVersionInfo);
    IOLog("PICASSO_VENUS ctrl_status=%x fw_ver=%x hw_ver=%x cpu_status=%x intr_st=%x imask=%x rb_uc=%x rb_qtbl=%x rb_qinfo=%x rb_ucsz=%x irqs=%u last_st=%x\n",
        ctrlSt, fwVerReg, gV.hwVersion, rd32(gV.mmio, kVenusWrapperCpuStatus),
        rd32(gV.mmio, kVenusWrapperIntrStatus), rd32(gV.mmio, kVenusWrapperIntrMask),
        rbUc, rbQtbl, rbQinfo, rbUcsz, gV.hwIrqs, gV.lastIntrStatus);
    smmuCheckFault("after-ctrl-init");
    if (!ctrlSt || (ctrlSt & 0xfeu) == 0x4u) {
        drainDbgQueue();
        logSfrTail();
        return -EIO;
    }

    // Send HFI_CMD_SYS_INIT
    IOLockLock(gV.lock);
    gV.sysInitDone = 0u;
    gV.sysInitErr = 0u;
    HfiCmdSysInitPacket initPkt = { sizeof(initPkt), HFI_CMD_SYS_INIT, HFI_VIDEO_ARCH_OX };
    int e = hfiSendPkt(&initPkt);
    if (!e && !waitCondLocked(&gV.sysInitDone, 1000u)) {
        smmuCheckFault("after-sys-init");
        cacheCleanInv(kVa0, 4096u);
        IOLog("PICASSO_VENUS after_init irqs=%u last_st=%x kva_q0w=%u\n",
            gV.hwIrqs, gV.lastIntrStatus, kw[sizeof(HfiQueueTableHeader) / 4u + 13u]);
        hfiRingH2a();
        if (!waitCondLocked(&gV.sysInitDone, 1000u)) {
            smmuCheckFault("after-rering");
            IOLog("PICASSO_VENUS after_rering irqs=%u last_st=%x\n", gV.hwIrqs, gV.lastIntrStatus);
            e = -ETIMEDOUT;
        }
    }
    if (!e && gV.sysInitErr) e = -EIO;

    if (!e) {
        uint32_t dbgCfg[7] = { 28u, HFI_CMD_SYS_SET_PROPERTY, 1u, HFI_PROPERTY_SYS_DEBUG_CONFIG, 0x3fu, HFI_DEBUG_MODE_QUEUE, 0u };
        (void)hfiSendPkt(dbgCfg);
        gV.sysPropDone = 0u;
        HfiCmdSysGetPropertyPacket verPkt = { sizeof(verPkt), HFI_CMD_SYS_GET_PROPERTY, 1u, HFI_PROPERTY_SYS_IMAGE_VERSION };
        (void)hfiSendPkt(&verPkt);
        (void)waitCondLocked(&gV.sysPropDone, 500u);
    } else {
        const volatile auto *qh = reinterpret_cast<const volatile HfiQueueHeader *>(
            gV.hfiQueue.va + sizeof(HfiQueueTableHeader));
        const volatile auto *q0d = reinterpret_cast<const volatile uint32_t *>(
            gV.hfiQueue.va + venus_hfi_q_data_offset(0));
        IOLog("PICASSO_VENUS sys_fail ctrl=%x ver=%x cpu=%x intr=%x q0=(%u,%u,%u,%u) q1=(%u,%u,%u,%u) q2=(%u,%u,%u,%u) q0d=(%x,%x,%x)\n",
            rd32(gV.mmio, kVenusCpuCsCtrlStatus), rd32(gV.mmio, kVenusCpuCsVersionInfo),
            rd32(gV.mmio, kVenusWrapperCpuStatus), rd32(gV.mmio, kVenusWrapperIntrStatus),
            qh[0].qhdr_read_idx, qh[0].qhdr_write_idx, qh[0].qhdr_rx_req, qh[0].qhdr_tx_req,
            qh[1].qhdr_read_idx, qh[1].qhdr_write_idx, qh[1].qhdr_rx_req, qh[1].qhdr_tx_req,
            qh[2].qhdr_read_idx, qh[2].qhdr_write_idx, qh[2].qhdr_rx_req, qh[2].qhdr_tx_req,
            q0d[0], q0d[1], q0d[2]);
        drainDbgQueue();
        logSfrTail();
    }
    IOLockUnlock(gV.lock);
    smmuCheckFault("after-sys-init");
    IOLog("PICASSO_VENUS sys_init error=%d sys_err=%x irqs=%u codecs=%x fw=\"%s\"\n",
        e, gV.sysInitErr, gV.hwIrqs, gV.codecsMask, gV.fwVersion);
    return e;
}

// ---- Session Operations (all called with gV.lock held) ----
static void writeSlotPtesLocked(uint32_t slotIova, uint32_t slotPages, IOMemoryDescriptor *desc,
                                uint32_t descBaseOff, bool cleanDram) {
    auto *l3 = reinterpret_cast<uint64_t *>(gV.l3Tbl.va);
    uint32_t startPage = (slotIova - kVenusIovaBase) / 4096u;
    uint32_t mapped = 0;
    IOByteCount off = descBaseOff;
    while (mapped < slotPages) {
        IOByteCount segLen = 0;
        addr64_t pa = desc->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
        uint32_t segPages = static_cast<uint32_t>(segLen / 4096u);
        if (cleanDram && pa && segPages) {
            uint32_t todo = (mapped + segPages <= slotPages) ? segPages : (slotPages - mapped);
            flush_dcache64(pa, todo * 4096u, 1);
        }
        for (uint32_t k = 0; k < segPages && mapped < slotPages; ++k, ++mapped) {
            l3[startPage + mapped] = picasso_venus_smmu_leaf_pte(pa + uint64_t(k) * 4096ULL);
        }
        off += IOByteCount(segPages) * 4096u;
    }
    cacheCleanInv(&l3[startPage], size_t(slotPages) * sizeof(uint64_t));
    dsbSy();
    (void)picasso_venus_smmu_tlbi(gV.smmuPlan,
        [](unsigned o) -> uint32_t { return rd32(gV.smmu, o); },
        [](unsigned o, uint32_t v) { wr32(gV.smmu, o, v); dsbSy(); });
}

static void unbindOutputSlotLocked(VenusSession *s, uint32_t slot, bool restorePtes) {
    if (!s || slot >= kPicassoVenusMaxOutputSlots || !s->extBound[slot]) return;
    if (restorePtes && s->outputBuf.iova && s->outputBuf.desc && s->slotBytes) {
        uint32_t slotPages = s->slotBytes / 4096u;
        uint32_t slotIova = s->outputBuf.iova + slot * s->slotBytes;
        writeSlotPtesLocked(slotIova, slotPages, s->outputBuf.desc, slot * s->slotBytes, false);
    }
    if (s->extDesc[slot]) {
        s->extDesc[slot]->complete();
        s->extDesc[slot]->release();
        s->extDesc[slot] = nullptr;
    }
    s->extBound[slot] = false;
    s->extTag[slot] = 0;
}

static int bindOutputSlotLocked(VenusSession *s, task_t task, uint32_t slot, uint64_t userVa,
                                uint32_t len, uint64_t tag, uint32_t *outPages) {
    if (!s || !s->active || !task || slot >= s->opbSlots || !s->outputBuf.iova || !s->slotBytes)
        return -EINVAL;
    if (s->opbWithFw[slot] || s->holdingFtbs) return -EBUSY;
    if (!userVa || (userVa & 4095ULL) || len < s->slotBytes) return -EINVAL;

    unbindOutputSlotLocked(s, slot, false);

    IOMemoryDescriptor *desc = IOMemoryDescriptor::withAddressRange(
        mach_vm_address_t(userVa), mach_vm_size_t(s->slotBytes), kIODirectionInOut, task);
    if (!desc) return -ENOMEM;
    if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        desc->release();
        return -EFAULT;
    }

    uint32_t slotPages = s->slotBytes / 4096u;
    uint32_t checked = 0;
    IOByteCount off = 0;
    bool ok = true;
    while (off < s->slotBytes) {
        IOByteCount segLen = 0;
        addr64_t pa = desc->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
        if (!pa || (pa & 4095ULL) || pa >= (1ULL << 36) || segLen < 4096u) {
            ok = false;
            break;
        }
        uint32_t segPages = static_cast<uint32_t>(segLen / 4096u);
        checked += segPages;
        off += IOByteCount(segPages) * 4096u;
    }
    if (!ok || checked < slotPages) {
        desc->complete();
        desc->release();
        return -EFAULT;
    }

    uint32_t slotIova = s->outputBuf.iova + slot * s->slotBytes;
    writeSlotPtesLocked(slotIova, slotPages, desc, 0u, true);

    s->extDesc[slot] = desc;
    s->extTag[slot] = tag;
    s->extBound[slot] = true;
    s->opbWithUser[slot] = false;
    if (outPages) *outPages = slotPages;
    return 0;
}

static void queueOutputSlot(VenusSession *s, uint32_t slot) {
    if (slot >= s->opbSlots || s->opbWithFw[slot] || s->opbWithUser[slot] ||
        s->opbReadOnly[slot] || !s->startDone || s->stopDone || s->holdingFtbs) return;
    uint32_t iova = s->outputBuf.iova + slot * s->slotBytes;
    if (hfiSendFtb(s->sid, 1u, slot, iova, s->slotBytes) == 0)
        s->opbWithFw[slot] = true;
}

static void queueAllFreeOutputSlots(VenusSession *s) {
    for (uint32_t i = 0; i < s->opbSlots; ++i) queueOutputSlot(s, i);
}

static void queueAllFreeDpb(VenusSession *s) {
    for (uint32_t i = 0; i < s->dpbCount; ++i) {
        if (!s->dpbWithFw[i] && !s->dpbReadOnly[i] && s->startDone && !s->stopDone && !s->holdingFtbs) {
            if (hfiSendFtb(s->sid, 0u, i, s->dpbBufs[i].iova, s->dpbBufs[i].bytes) == 0)
                s->dpbWithFw[i] = true;
        }
    }
}

static int queryBufReqsLocked(VenusSession *s) {
    s->gotPropInfo = 0u;
    s->hasReqs = false;
    uint32_t gpPkt[5] = { 20u, HFI_CMD_SESSION_GET_PROPERTY, s->sid, 1u, HFI_PROPERTY_CONFIG_BUFFER_REQUIREMENTS };
    int e = hfiSendPkt(gpPkt);
    if (e) return e;
    if (!waitCondLocked(&s->gotPropInfo, 1000u, s) || !s->hasReqs) return -ETIMEDOUT;
    return 0;
}

static int setupDpbAndOutputPropsLocked(VenusSession *s, uint32_t w, uint32_t h, uint32_t dpbMinOverride) {
    uint32_t refW = w > s->maxWidth ? w : s->maxWidth;
    uint32_t refH = h > s->maxHeight ? h : s->maxHeight;
    uint32_t dpbSize = s->reqs[HFI_BUFFER_OUTPUT].buffer_size;
    uint32_t calcDpbSize = venus_nv12_ubwc_size(refW, refH);
    if (calcDpbSize > dpbSize) dpbSize = calcDpbSize;
    uint32_t dpbCnt = s->reqs[HFI_BUFFER_OUTPUT].buffer_count_min;
    if (s->reqs[HFI_BUFFER_OUTPUT].buffer_count_min_host > dpbCnt)
        dpbCnt = s->reqs[HFI_BUFFER_OUTPUT].buffer_count_min_host;
    if (dpbMinOverride > dpbCnt) dpbCnt = dpbMinOverride;
    if (dpbCnt < 8u) dpbCnt = 8u;
    if (dpbCnt > kMaxDpbBufs) dpbCnt = kMaxDpbBufs;

    const auto &r2 = s->reqs[HFI_BUFFER_OUTPUT2];
    uint32_t opbMinCnt = r2.buffer_count_min;
    if (r2.buffer_count_min_host > opbMinCnt) opbMinCnt = r2.buffer_count_min_host;
    if (opbMinCnt > s->opbSlots && opbMinCnt <= kPicassoVenusMaxOutputSlots) {
        IOLog("PICASSO_VENUS sess=%x opb slots=%u < req_min=%u (bufBytes=%u slotBytes=%u)\n",
            s->sid, s->opbSlots, opbMinCnt, s->outputBuf.bytes, s->slotBytes);
        return -ENOSPC;
    }

    // Match SM7250 venus_core.c alloc_outputs order: DPB size/count then OUTPUT2 size/count
    uint32_t minSz[2] = { HFI_BUFFER_OUTPUT, dpbSize };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_BUFFER_SIZE_MINIMUM, minSz, 8u);
    uint32_t bca[3] = { HFI_BUFFER_OUTPUT, dpbCnt, dpbCnt };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL, bca, 12u);

    uint32_t opbMinSz[2] = { HFI_BUFFER_OUTPUT2, s->slotBytes };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_BUFFER_SIZE_MINIMUM, opbMinSz, 8u);
    bca[0] = HFI_BUFFER_OUTPUT2; bca[1] = s->opbSlots; bca[2] = s->opbSlots;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL, bca, 12u);

    if (s->dpbCount > 0u && s->dpbBufs[0].bytes >= dpbSize) {
        for (uint32_t i = s->dpbCount; i < dpbCnt; ++i) {
            if (!dmaAllocMapped(dpbSize, &s->dpbBufs[i])) return -ENOMEM;
            s->dpbWithFw[i] = false;
            s->dpbReadOnly[i] = false;
            ++s->dpbCount;
        }
    } else if (s->dpbCount == 0u) {
        for (uint32_t i = 0; i < dpbCnt; ++i) {
            if (!dmaAllocMapped(dpbSize, &s->dpbBufs[i])) return -ENOMEM;
            s->dpbWithFw[i] = false;
            s->dpbReadOnly[i] = false;
            ++s->dpbCount;
        }
    } else {
        IOLog("PICASSO_VENUS sess=%x warning dpb size grew %u -> %u\n", s->sid, s->dpbBufs[0].bytes, dpbSize);
        return -ENOSPC;
    }

    IOLog("PICASSO_VENUS sess=%x bufs w=%u h=%u dpb=%ux%u opb=%ux%u persist=%u scratch=%u\n",
        s->sid, w, h, s->dpbCount, s->dpbBufs[0].bytes, s->opbSlots, s->slotBytes, s->persistCount, s->scratchCount);
    return 0;
}

static int setupInternalAndDpbBuffers(VenusSession *s, uint32_t w, uint32_t h, uint32_t dpbMinOverride) {
    int e = queryBufReqsLocked(s);
    if (e) return e;

    // Allocate SCRATCH* then PERSIST* in SM7250 venus_core.c order.
    static const uint32_t scratchTypesList[] = {
        HFI_BUFFER_INTERNAL_SCRATCH, HFI_BUFFER_INTERNAL_SCRATCH1, HFI_BUFFER_INTERNAL_SCRATCH2
    };
    for (uint32_t bt : scratchTypesList) {
        const auto &r = s->reqs[bt];
        if (!r.buffer_size) continue;
        uint32_t haveCnt = 0u;
        for (uint32_t i = 0; i < s->scratchCount; ++i) {
            if (s->scratchTypes[i] == bt && s->scratchSizes[i] >= r.buffer_size) ++haveCnt;
        }
        uint32_t cnt = r.buffer_count_actual ? r.buffer_count_actual : (r.buffer_count_min ? r.buffer_count_min : 1u);
        for (uint32_t k = haveCnt; k < cnt; ++k) {
            if (s->scratchCount >= kMaxInternalBufs) return -ENOMEM;
            DmaBuf &db = s->scratchBufs[s->scratchCount];
            if (!dmaAllocMapped(r.buffer_size, &db)) return -ENOMEM;
            s->scratchTypes[s->scratchCount] = bt;
            s->scratchSizes[s->scratchCount] = db.bytes;
            ++s->scratchCount;
            hfiSendSessionSetBuf(s->sid, bt, db.bytes, db.iova);
        }
    }
    if (s->persistCount == 0u) {
        static const uint32_t persistTypes[] = { HFI_BUFFER_INTERNAL_PERSIST, HFI_BUFFER_INTERNAL_PERSIST1 };
        for (uint32_t bt : persistTypes) {
            const auto &r = s->reqs[bt];
            if (!r.buffer_size) continue;
            uint32_t cnt = r.buffer_count_actual ? r.buffer_count_actual : (r.buffer_count_min ? r.buffer_count_min : 1u);
            for (uint32_t k = 0; k < cnt; ++k) {
                if (s->persistCount >= 4u) return -ENOMEM;
                DmaBuf &db = s->persistBufs[s->persistCount];
                if (!dmaAllocMapped(r.buffer_size, &db)) return -ENOMEM;
                ++s->persistCount;
                hfiSendSessionSetBuf(s->sid, bt, db.bytes, db.iova);
            }
        }
    }

    return setupDpbAndOutputPropsLocked(s, w, h, dpbMinOverride);
}

static int configureSessionAndAllocateLocked(VenusSession *s, uint32_t w, uint32_t h, uint32_t reqSlots) {
    uint32_t fsz[3] = { HFI_BUFFER_INPUT, w, h };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_FRAME_SIZE, fsz, 12u);

    uint32_t fmt[2] = { HFI_BUFFER_OUTPUT, HFI_COLOR_FORMAT_NV12_UBWC };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_UNCOMPRESSED_FORMAT_SELECT, fmt, 8u);

    uint32_t ms[2] = { HFI_BUFFER_OUTPUT2, 1u };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_VDEC_MULTI_STREAM, ms, 8u);
    ms[0] = HFI_BUFFER_OUTPUT; ms[1] = 0u;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_VDEC_MULTI_STREAM, ms, 8u);

    fsz[0] = HFI_BUFFER_OUTPUT2;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_FRAME_SIZE, fsz, 12u);
    fmt[0] = HFI_BUFFER_OUTPUT2; fmt[1] = HFI_COLOR_FORMAT_NV12;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_UNCOMPRESSED_FORMAT_SELECT, fmt, 8u);

    int e = queryBufReqsLocked(s);
    if (e) return e;

    uint32_t nin = s->reqs[HFI_BUFFER_INPUT].buffer_count_actual;
    if (nin < 4u) nin = 4u;
    if (nin > 8u) nin = 8u;
    uint32_t bca[3] = { HFI_BUFFER_INPUT, nin, nin };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL, bca, 12u);

    uint32_t wm = (w * h <= 1280u * 720u) ? HFI_WORKMODE_1 : HFI_WORKMODE_2;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_WORK_MODE, &wm, 4u);
    uint32_t route = gV.irisDisableMultipipe ? 1u : 2u;
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_WORK_ROUTE, &route, 4u);

    e = queryBufReqsLocked(s);
    if (e) return e;

    const auto &r2 = s->reqs[HFI_BUFFER_OUTPUT2];
    uint32_t slots = reqSlots ? reqSlots : 18u;
    if (r2.buffer_count_min > slots) slots = r2.buffer_count_min;
    if (r2.buffer_count_min_host > slots) slots = r2.buffer_count_min_host;
    if (slots < 8u) slots = 8u;
    if (slots > kPicassoVenusMaxOutputSlots) slots = kPicassoVenusMaxOutputSlots;
    uint32_t slotBytes = s->slotBytes;
    if (r2.buffer_size > slotBytes) slotBytes = (r2.buffer_size + 4095u) & ~4095u;
    s->opbSlots = slots;
    s->slotBytes = slotBytes;

    if (!dmaAllocMapped(s->opbSlots * s->slotBytes, &s->outputBuf)) return -ENOMEM;

    // Allocate internal SCRATCH*/PERSIST* + DPB UBWC + OUTPUT2 props using current reqs
    static const uint32_t scratchTypesList[] = {
        HFI_BUFFER_INTERNAL_SCRATCH, HFI_BUFFER_INTERNAL_SCRATCH1, HFI_BUFFER_INTERNAL_SCRATCH2
    };
    for (uint32_t bt : scratchTypesList) {
        const auto &r = s->reqs[bt];
        if (!r.buffer_size) continue;
        uint32_t cnt = r.buffer_count_actual ? r.buffer_count_actual : (r.buffer_count_min ? r.buffer_count_min : 1u);
        for (uint32_t k = 0; k < cnt; ++k) {
            if (s->scratchCount >= kMaxInternalBufs) return -ENOMEM;
            DmaBuf &db = s->scratchBufs[s->scratchCount];
            if (!dmaAllocMapped(r.buffer_size, &db)) return -ENOMEM;
            s->scratchTypes[s->scratchCount] = bt;
            s->scratchSizes[s->scratchCount] = db.bytes;
            ++s->scratchCount;
            hfiSendSessionSetBuf(s->sid, bt, db.bytes, db.iova);
        }
    }
    static const uint32_t persistTypes[] = { HFI_BUFFER_INTERNAL_PERSIST, HFI_BUFFER_INTERNAL_PERSIST1 };
    for (uint32_t bt : persistTypes) {
        const auto &r = s->reqs[bt];
        if (!r.buffer_size) continue;
        uint32_t cnt = r.buffer_count_actual ? r.buffer_count_actual : (r.buffer_count_min ? r.buffer_count_min : 1u);
        for (uint32_t k = 0; k < cnt; ++k) {
            if (s->persistCount >= 4u) return -ENOMEM;
            DmaBuf &db = s->persistBufs[s->persistCount];
            if (!dmaAllocMapped(r.buffer_size, &db)) return -ENOMEM;
            ++s->persistCount;
            hfiSendSessionSetBuf(s->sid, bt, db.bytes, db.iova);
        }
    }

    return setupDpbAndOutputPropsLocked(s, w, h, 0u);
}

static void closeSessionLocked(VenusSession *s) {
    if (!s || !s->active) return;
    if (gV.ready && s->startDone && !s->sessionEndDone) {
        s->flushDone = 0u;
        HfiCmdSessionFlushPacket fp = { sizeof(fp), HFI_CMD_SESSION_FLUSH, s->sid, HFI_FLUSH_ALL };
        if (hfiSendPkt(&fp) == 0) (void)waitCondLocked(&s->flushDone, 500u);

        s->stopDone = 0u;
        hfiSendSessionCmd(s->sid, HFI_CMD_SESSION_STOP);
        (void)waitCondLocked(&s->stopDone, 500u);

        s->relResDone = 0u;
        hfiSendSessionCmd(s->sid, HFI_CMD_SESSION_RELEASE_RESOURCES);
        (void)waitCondLocked(&s->relResDone, 500u);
    }
    if (gV.ready && !s->sessionEndDone) {
        auto relBuf = [&](uint32_t bt, uint32_t sz, uint32_t iova) {
            s->relBufDone = 0u;
            uint32_t p[9] = { 36u, HFI_CMD_SESSION_RELEASE_BUFFERS, s->sid, bt, sz, 0u, 1u, 1u, iova };
            if (hfiSendPkt(p) == 0) (void)waitCondLocked(&s->relBufDone, 500u);
        };
        for (uint32_t i = s->scratchCount; i-- > 0;)
            relBuf(s->scratchTypes[i], s->scratchSizes[i], s->scratchBufs[i].iova);
        for (uint32_t i = s->persistCount; i-- > 0;)
            relBuf(HFI_BUFFER_INTERNAL_PERSIST, s->persistBufs[i].bytes, s->persistBufs[i].iova);
        hfiSendSessionCmd(s->sid, HFI_CMD_SYS_SESSION_END);
        (void)waitCondLocked(&s->sessionEndDone, 500u);
    }
    for (uint32_t i = 0; i < s->opbSlots; ++i) unbindOutputSlotLocked(s, i, false);
    for (uint32_t i = 0; i < s->dpbCount; ++i) dmaFree(&s->dpbBufs[i]);
    for (uint32_t i = 0; i < s->persistCount; ++i) dmaFree(&s->persistBufs[i]);
    for (uint32_t i = 0; i < s->scratchCount; ++i) dmaFree(&s->scratchBufs[i]);
    dmaFree(&s->inputBuf);
    dmaFree(&s->outputBuf);
    s->active = false;
    for (unsigned i = 0; i < 8u; ++i) if (gV.activeSessions[i] == s) gV.activeSessions[i] = nullptr;
}

static int handleSeqChangeIfNeededLocked(VenusSession *s) {
    if (!s->seqChanged) return 0;
    s->seqChanged = 0u;
    uint32_t nw = s->seqWidth ? s->seqWidth : s->width;
    uint32_t nh = s->seqHeight ? s->seqHeight : s->height;
    VenusNv12Layout lay = venus_nv12_linear_layout(nw, nh);
    if (lay.totalBytes > s->slotBytes) {
        IOLog("PICASSO_VENUS seq size %u > slot %u\n", lay.totalBytes, s->slotBytes);
        return -ENOSPC;
    }

    if (s->seqInsufficient) {
        s->holdingFtbs = true;
        s->flushDone = 0u;
        HfiCmdSessionFlushPacket fp = { sizeof(fp), HFI_CMD_SESSION_FLUSH, s->sid, HFI_FLUSH_OUTPUT };
        int fe = hfiSendPkt(&fp);
        if (!fe) (void)waitCondLocked(&s->flushDone, 1000u, s);
        for (uint32_t i = 0; i < s->opbSlots; ++i) {
            s->opbReadOnly[i] = false;
            unbindOutputSlotLocked(s, i, true);
        }
    }

    s->width = nw; s->height = nh;
    s->yStride = lay.yStride; s->yScanlines = lay.yScanlines;
    s->uvOffset = lay.uvOffset; s->uvStride = lay.uvStride;

    uint32_t fsz[3] = { HFI_BUFFER_OUTPUT2, nw, nh };
    hfiSendSessionProp(s->sid, HFI_PROPERTY_PARAM_FRAME_SIZE, fsz, 12u);

    if (s->seqInsufficient) {
        int e = setupInternalAndDpbBuffers(s, nw, nh, s->seqDpbMin);
        s->holdingFtbs = false;
        if (e) return e;
        queueAllFreeDpb(s);
        queueAllFreeOutputSlots(s);
        hfiSendSessionCmd(s->sid, HFI_CMD_SESSION_CONTINUE);
    } else {
        hfiSendSessionCmd(s->sid, HFI_CMD_SESSION_CONTINUE);
        queueAllFreeDpb(s);
        queueAllFreeOutputSlots(s);
    }
    return 0;
}

// ---- Boot Worker ----
static void bootWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "picasso-venus");
    unsigned ready = 0;
    for (unsigned i = 0; i < 240u && !ready; ++i) {
        ready = native_ufs_store_ready();
        if (!ready) IOSleep(500);
    }
    if (!ready) {
        IOLog("PICASSO_VENUS boot error=-11 stage=ufs-ready\n");
        return;
    }
    // Wait so ADSP has finished booting/voting CX & PIL, and vote lcx.lvl + xo.lvl before PLL calibration.
    IOSleep(9500);
    if (picasso_rpmh_adsp_resources && picasso_rpmh_active_write) {
        PicassoArcResource rails[3] = {};
        int re = picasso_rpmh_adsp_resources(rails);
        if (re == 0) {
            int r0 = picasso_rpmh_active_write(rails[0].address, rails[0].index);
            int r2 = picasso_rpmh_active_write(rails[2].address, rails[2].index);
            IOLog("PICASSO_VENUS rpmh vote lcx=%d xo=%d\n", r0, r2);
        } else {
            IOLog("PICASSO_VENUS rpmh plan err=%d\n", re);
        }
    }
    if (picasso_rpmh_vote_venus_bcms) {
        int be = picasso_rpmh_vote_venus_bcms();
        IOLog("PICASSO_VENUS rpmh vote_bcms=%d\n", be);
    }

    int e = initClocksAndPower();
    if (e) { gV.lastError = e; IOLog("PICASSO_VENUS fail clocks=%d\n", e); return; }
    e = initSmmu();
    if (e) { gV.lastError = e; IOLog("PICASSO_VENUS fail smmu=%d\n", e); return; }
    e = prepareIris1BeforePas();
    if (e) { gV.lastError = e; IOLog("PICASSO_VENUS fail pre_pas=%d\n", e); return; }
    e = bootVenusFirmware();
    if (e) { gV.lastError = e; IOLog("PICASSO_VENUS fail pil=%d\n", e); return; }
    if (picasso_scm_video_mem_protect) {
        int mpErr = picasso_scm_video_mem_protect(0x0u, 0x25800000u, 0x01000000u, 0x24800000u);
        if (mpErr) { gV.lastError = mpErr; IOLog("PICASSO_VENUS fail mem_protect=%d\n", mpErr); return; }
    }
    e = bootIris1Controller();
    if (e) { gV.lastError = e; IOLog("PICASSO_VENUS fail iris1=%d\n", e); return; }

    gV.ready = 1u;
    IOLog("PICASSO_VENUS ready=1 codecs=%x pll=%u fw=\"%s\"\n", gV.codecsMask, gV.pllRateMhz, gV.fwVersion);
}

// ---- sysctl kern.venus_stats ----
static int venusStatsSysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
    if (req->newptr) return EPERM;
    char buf[256];
    int len = snprintf(buf, sizeof(buf),
        "ready=%u codecs=%x pll=%u irqs=%u sess=%u etb=%u ebd=%u fbd=%u frames=%u zc=%u fsr=%x err=%d fw=\"%.64s\"",
        gV.ready, gV.codecsMask, gV.pllRateMhz, gV.hwIrqs, gV.sessionsOpened,
        gV.etbCount, gV.ebdCount, gV.fbdCount, gV.framesDecoded, gV.zeroCopyFrames,
        gV.smmuFsr, gV.lastError, gV.fwVersion);
    if (len < 0) return EINVAL;
    size_t outLen = size_t(len) < sizeof(buf) ? size_t(len) + 1u : sizeof(buf);
    return SYSCTL_OUT(req, buf, outLen);
}
SYSCTL_OID_MANUAL(_kern, OID_AUTO, venus_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
                  NULL, 0, venusStatsSysctl, "A", "Qualcomm SM7250 Venus decoder stats");

} // namespace

// ---- IOKit Service & UserClient ----
class PicassoVenus : public IOService {
    OSDeclareDefaultStructors(PicassoVenus)
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        if (!setProperty("IOUserClientClass", "PicassoVenusUserClient") ||
            !setProperty("NativeSandboxGrantProcess",
                "venustest,SpringBoard,mediaserverd,VTDecoderXPCService,mediaplaybackd,"
                "MobileSlideShow,Photos,Camera,MobileSafari,com.apple.WebKit,"
                "AVConference,backboardd,mediaremoted,coremediaiod,YouTube,"
                "mediaanalysisd,mediaparserd,PosterBoard") ||
            !setProperty("PicassoVenusABIVersion", uint64_t(kPicassoVenusAbiVersion), 32)) return false;
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(PicassoVenus, IOService)

class PicassoVenusUserClient : public IOUserClient {
    OSDeclareDefaultStructors(PicassoVenusUserClient)
    VenusSession sess {};
    task_t clientTask = nullptr;
    bool closed = false;
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *props) override {
        IOReturn priv = clientHasPrivilege(task, kIOClientPrivilegeAdministrator);
        proc_t p = proc_self();
        bool plat = p && proc_task(p) == task && csproc_get_platform_binary(p);
        unsigned injectApps = 0;
        (void)PE_parse_boot_argn("picasso_inject_apps", &injectApps, sizeof(injectApps));
        if (p) proc_rele(p);
        if (type || (priv != kIOReturnSuccess && !plat && injectApps != 1u)) return false;
        clientTask = task;
        return IOUserClient::initWithTask(task, security, type, props);
    }
    bool start(IOService *provider) override {
        return OSDynamicCast(PicassoVenus, provider) && IOUserClient::start(provider);
    }
    IOReturn clientClose() override {
        if (gV.lock) {
            IOLockLock(gV.lock);
            closed = true;
            closeSessionLocked(&sess);
            IOLockUnlock(gV.lock);
        }
        terminate();
        return kIOReturnSuccess;
    }
    IOReturn clientDied() override { return clientClose(); }

    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        if (!options || !memory) return kIOReturnBadArgument;
        *memory = nullptr;
        if (!gV.lock) return kIOReturnNotReady;
        IOLockLock(gV.lock);
        IOMemoryDescriptor *desc = nullptr;
        if (!closed && sess.active) {
            if (type == kPicassoVenusMemInput) desc = sess.inputBuf.desc;
            else if (type == kPicassoVenusMemOutput) desc = sess.outputBuf.desc;
        }
        if (desc) desc->retain();
        IOLockUnlock(gV.lock);
        if (!desc) return kIOReturnNotReady;
        *memory = desc;
        *options = (*options & ~kIOMapCacheMask) | kIOMapDefaultCache;
        return kIOReturnSuccess;
    }

    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *a,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        if (!a || a->scalarInputCount || a->scalarOutputCount ||
            a->structureInputDescriptor || a->structureOutputDescriptor || a->asyncWakePort)
            return kIOReturnBadArgument;
        if (!gV.lock) return kIOReturnNotReady;

        if (selector == kPicassoVenusGetStatus) {
            if (a->structureInputSize || !a->structureOutput || a->structureOutputSize != sizeof(PicassoVenusStatus))
                return kIOReturnBadArgument;
            auto *st = static_cast<PicassoVenusStatus *>(a->structureOutput);
            bzero(st, sizeof(*st));
            st->version = kPicassoVenusAbiVersion;
            st->ready = gV.ready;
            st->codecsMask = gV.codecsMask;
            st->pllRateMhz = gV.pllRateMhz;
            st->hwVersion = gV.hwVersion;
            st->hwIrqs = gV.hwIrqs;
            st->sessionsOpened = gV.sessionsOpened;
            st->framesDecoded = gV.framesDecoded;
            st->etbCount = gV.etbCount;
            st->ebdCount = gV.ebdCount;
            st->fbdCount = gV.fbdCount;
            st->smmuFsr = gV.smmuFsr;
            st->lastError = gV.lastError;
            memcpy(st->fwVersion, gV.fwVersion, sizeof(st->fwVersion));
            return kIOReturnSuccess;
        }

        IOLockLock(gV.lock);
        if (closed) { IOLockUnlock(gV.lock); return kIOReturnNotOpen; }
        if (!gV.ready) { IOLockUnlock(gV.lock); return kIOReturnNotReady; }

        IOReturn ret = kIOReturnBadArgument;
        if (selector == kPicassoVenusSessionOpen) {
            if (a->structureInputSize != sizeof(PicassoVenusOpenReq) || !a->structureInput ||
                a->structureOutputSize != sizeof(PicassoVenusOpenResp) || !a->structureOutput) {
                IOLockUnlock(gV.lock); return kIOReturnBadArgument;
            }
            const auto *rq = static_cast<const PicassoVenusOpenReq *>(a->structureInput);
            auto *rp = static_cast<PicassoVenusOpenResp *>(a->structureOutput);
            closeSessionLocked(&sess);
            bzero(&sess, sizeof(sess));
            uint32_t hfiCodec = rq->codec == kPicassoVenusCodecH264 ? HFI_VIDEO_CODEC_H264 :
                                rq->codec == kPicassoVenusCodecHEVC ? HFI_VIDEO_CODEC_HEVC :
                                rq->codec == kPicassoVenusCodecVP8  ? HFI_VIDEO_CODEC_VP8  :
                                rq->codec == kPicassoVenusCodecVP9  ? HFI_VIDEO_CODEC_VP9  : 0u;
            if (!hfiCodec) { IOLockUnlock(gV.lock); return kIOReturnUnsupported; }
            uint32_t mw = rq->maxWidth ? rq->maxWidth : 1920u;
            uint32_t mh = rq->maxHeight ? rq->maxHeight : 1088u;
            if (mw < 96u) mw = 96u; if (mw > 4096u) mw = 4096u;
            if (mh < 96u) mh = 96u; if (mh > 2176u) mh = 2176u;
            VenusNv12Layout lay = venus_nv12_linear_layout(mw, mh);

            int slotIdx = -1;
            for (int i = 0; i < 8; ++i) if (!gV.activeSessions[i]) { slotIdx = i; break; }
            if (slotIdx < 0) { IOLockUnlock(gV.lock); return kIOReturnNoResources; }
            if (!dmaAllocMapped(kInputStagingSize, &sess.inputBuf)) {
                IOLockUnlock(gV.lock); return kIOReturnNoMemory;
            }
            sess.active = true;
            sess.sid = ++gV.nextSid + 0x1000u;
            sess.codec = rq->codec; sess.hfiCodec = hfiCodec;
            sess.width = mw; sess.height = mh; sess.maxWidth = mw; sess.maxHeight = mh;
            sess.slotBytes = lay.totalBytes;
            sess.yStride = lay.yStride; sess.yScanlines = lay.yScanlines;
            sess.uvOffset = lay.uvOffset; sess.uvStride = lay.uvStride;
            gV.activeSessions[slotIdx] = &sess;

            HfiCmdSysSessionInitPacket sip = { sizeof(sip), HFI_CMD_SYS_SESSION_INIT, sess.sid, HFI_VIDEO_DOMAIN_DECODER, hfiCodec };
            int e = hfiSendPkt(&sip);
            if (!e && (!waitCondLocked(&sess.sessionInitDone, 1000u, &sess) || sess.sessionInitErr)) e = -EIO;
            if (!e) {
                e = configureSessionAndAllocateLocked(&sess, mw, mh, rq->outputSlots);
            }
            if (!e) {
                hfiSendSessionCmd(sess.sid, HFI_CMD_SESSION_LOAD_RESOURCES);
                if (!waitCondLocked(&sess.loadResDone, 1000u, &sess) || sess.loadResErr) e = -EIO;
            }
            if (!e) {
                hfiSendSessionCmd(sess.sid, HFI_CMD_SESSION_START);
                if (!waitCondLocked(&sess.startDone, 1000u, &sess) || sess.startErr) e = -EIO;
            }
            if (e) {
                gV.lastError = e;
                closeSessionLocked(&sess);
                IOLockUnlock(gV.lock);
                return kIOReturnError;
            }
            queueAllFreeDpb(&sess);
            queueAllFreeOutputSlots(&sess);
            __atomic_fetch_add(&gV.sessionsOpened, 1u, __ATOMIC_RELAXED);
            char openProc[17] = {};
            proc_selfname(openProc, sizeof(openProc));
            IOLog("PICASSO_VENUS open pid=%d proc=%s sid=%x codec=%u %ux%u\n",
                proc_selfpid(), openProc, sess.sid, sess.codec, sess.width, sess.height);

            bzero(rp, sizeof(*rp));
            rp->version = kPicassoVenusAbiVersion;
            rp->sessionId = sess.sid;
            rp->inputMapBytes = sess.inputBuf.bytes;
            rp->outputMapBytes = sess.outputBuf.bytes;
            rp->outputSlots = sess.opbSlots;
            rp->slotBytes = sess.slotBytes;
            rp->width = sess.width; rp->height = sess.height;
            rp->yStride = sess.yStride; rp->yScanlines = sess.yScanlines;
            rp->uvOffset = sess.uvOffset; rp->uvStride = sess.uvStride;
            ret = kIOReturnSuccess;
        } else if (selector == kPicassoVenusSessionDecode) {
            if (a->structureInputSize != sizeof(PicassoVenusDecodeReq) || !a->structureInput ||
                a->structureOutputSize != sizeof(PicassoVenusDecodeResp) || !a->structureOutput) {
                IOLockUnlock(gV.lock); return kIOReturnBadArgument;
            }
            if (!sess.active) { IOLockUnlock(gV.lock); return kIOReturnNotOpen; }
            const auto *rq = static_cast<const PicassoVenusDecodeReq *>(a->structureInput);
            auto *rp = static_cast<PicassoVenusDecodeResp *>(a->structureOutput);
            bzero(rp, sizeof(*rp));

            if (rq->inputOffset > sess.inputBuf.bytes || rq->inputLength > sess.inputBuf.bytes - rq->inputOffset) {
                IOLockUnlock(gV.lock); return kIOReturnBadArgument;
            }
            int e = handleSeqChangeIfNeededLocked(&sess);
            if (!e && (rq->inputLength || (rq->flags & kPicassoVenusFlagEos))) {
                if (rq->inputLength) cacheCleanInv(sess.inputBuf.va + rq->inputOffset, rq->inputLength);
                dsbSy();
                HfiCmdSessionEtbCompressedPacket etb = {};
                etb.size = sizeof(etb);
                etb.packet_type = HFI_CMD_SESSION_EMPTY_BUFFER;
                etb.sid = sess.sid;
                etb.time_stamp_hi = uint32_t(rq->ptsUs >> 32);
                etb.time_stamp_lo = uint32_t(rq->ptsUs & 0xffffffffu);
                if (rq->flags & kPicassoVenusFlagEos) etb.flags |= HFI_BUFFERFLAG_EOS;
                else etb.flags |= HFI_BUFFERFLAG_ENDOFFRAME;
                if (rq->flags & kPicassoVenusFlagCodecConfig) etb.flags |= HFI_BUFFERFLAG_CODECCONFIG;
                if (rq->flags & kPicassoVenusFlagSyncFrame) etb.flags |= HFI_BUFFERFLAG_SYNCFRAME;
                etb.offset = 0u;
                etb.alloc_len = rq->inputLength ? ((rq->inputLength + 4095u) & ~4095u) : 4096u;
                etb.filled_len = rq->inputLength;
                etb.input_tag = ++sess.inputTagCounter;
                etb.packet_buffer = sess.inputBuf.iova + rq->inputOffset;
                uint32_t prevEbd = sess.ebdSeq;
                e = hfiSendPkt(&etb);
                if (!e) {
                    __atomic_fetch_add(&gV.etbCount, 1u, __ATOMIC_RELAXED);
                    uint32_t toMs = rq->timeoutMs ? rq->timeoutMs : 2000u;
                    uint64_t dl; clock_interval_to_deadline(toMs, kMillisecondScale, &dl);
                    unsigned waitPass = 0;
                    while (!sess.sessionError) {
                        hfiPumpLocked();
                        if (sess.seqChanged) {
                            e = handleSeqChangeIfNeededLocked(&sess);
                            if (e) break;
                        }
                        bool gotEbd = (sess.ebdSeq != prevEbd);
                        bool hasOut = (sess.readyHead != sess.readyTail);
                        if ((gotEbd || (rq->flags & kPicassoVenusFlagEos)) && hasOut) break;
                        if (gotEbd && (rq->flags & kPicassoVenusFlagNoWait)) break;
                        if (mach_absolute_time() >= dl) { if (!gotEbd) e = -ETIMEDOUT; break; }
                        IOLockUnlock(gV.lock);
                        if (waitPass < 3u) IODelay(50);
                        else IOSleep(1);
                        ++waitPass;
                        IOLockLock(gV.lock);
                    }
                }
            } else if (!e) {
                hfiPumpLocked();
                e = handleSeqChangeIfNeededLocked(&sess);
            }
            if (sess.sessionError) e = -EIO;
            if (sess.readyHead != sess.readyTail) {
                ReadyFrame rf = sess.ready[sess.readyHead];
                sess.readyHead = (sess.readyHead + 1u) & 15u;
                rp->hasFrame = 1u;
                rp->slotIndex = rf.slotIdx;
                rp->slotOffset = rf.slotIdx * sess.slotBytes;
                rp->filledLen = rf.filledLen;
                rp->width = sess.width; rp->height = sess.height;
                rp->cropW = rf.cropW; rp->cropH = rf.cropH;
                rp->yStride = sess.yStride; rp->yScanlines = sess.yScanlines;
                rp->uvOffset = sess.uvOffset; rp->uvStride = sess.uvStride;
                rp->flags = rf.flags; rp->picType = rf.picType; rp->ptsUs = rf.ptsUs;
                if (rf.slotIdx < kPicassoVenusMaxOutputSlots && sess.extBound[rf.slotIdx]) {
                    rp->flags |= kPicassoVenusFlagZeroCopy;
                    rp->surfaceTag = sess.extTag[rf.slotIdx];
                    __atomic_fetch_add(&gV.zeroCopyFrames, 1u, __ATOMIC_RELAXED);
                } else {
                    size_t cleanBytes = rf.filledLen;
                    if (cleanBytes > sess.slotBytes) cleanBytes = sess.slotBytes;
                    cleanBytes = (cleanBytes + 63u) & ~size_t(63u);
                    if (cleanBytes > sess.slotBytes) cleanBytes = sess.slotBytes;
                    cacheCleanInv(sess.outputBuf.va + rf.slotIdx * sess.slotBytes, cleanBytes);
                }
            }
            rp->status = e;
            smmuCheckFault("decode");
            ret = kIOReturnSuccess;
        } else if (selector == kPicassoVenusSessionReleaseSlot) {
            if (a->structureInputSize != sizeof(PicassoVenusReleaseReq) || !a->structureInput || a->structureOutputSize) {
                IOLockUnlock(gV.lock); return kIOReturnBadArgument;
            }
            if (!sess.active) { IOLockUnlock(gV.lock); return kIOReturnNotOpen; }
            const auto *rq = static_cast<const PicassoVenusReleaseReq *>(a->structureInput);
            if (rq->slotIndex >= sess.opbSlots) { IOLockUnlock(gV.lock); return kIOReturnBadArgument; }
            if (sess.extBound[rq->slotIndex]) unbindOutputSlotLocked(&sess, rq->slotIndex, true);
            sess.opbWithUser[rq->slotIndex] = false;
            queueOutputSlot(&sess, rq->slotIndex);
            ret = kIOReturnSuccess;
        } else if (selector == kPicassoVenusSessionBindSlot) {
            if (a->structureInputSize != sizeof(PicassoVenusBindSlotReq) || !a->structureInput ||
                a->structureOutputSize != sizeof(PicassoVenusBindSlotResp) || !a->structureOutput) {
                IOLockUnlock(gV.lock); return kIOReturnBadArgument;
            }
            if (!sess.active) { IOLockUnlock(gV.lock); return kIOReturnNotOpen; }
            const auto *rq = static_cast<const PicassoVenusBindSlotReq *>(a->structureInput);
            auto *rp = static_cast<PicassoVenusBindSlotResp *>(a->structureOutput);
            bzero(rp, sizeof(*rp));
            uint32_t boundPages = 0;
            int e = bindOutputSlotLocked(&sess, clientTask, rq->slotIndex, rq->userAddress,
                                         rq->length, rq->surfaceTag, &boundPages);
            static unsigned bindLogs = 0;
            if (bindLogs < 8u) {
                ++bindLogs;
                IOLog("PICASSO_VENUS bind sid=%x slot=%u va=%llx len=%u err=%d pages=%u\n",
                      sess.sid, rq->slotIndex, (unsigned long long)rq->userAddress,
                      rq->length, e, boundPages);
            }
            rp->status = e;
            rp->boundPages = boundPages;
            if (!e) queueOutputSlot(&sess, rq->slotIndex);
            ret = kIOReturnSuccess;
        } else if (selector == kPicassoVenusSessionFlush) {
            if (!sess.active) { IOLockUnlock(gV.lock); return kIOReturnNotOpen; }
            sess.flushDone = 0u;
            HfiCmdSessionFlushPacket fp = { sizeof(fp), HFI_CMD_SESSION_FLUSH, sess.sid, HFI_FLUSH_ALL };
            int e = hfiSendPkt(&fp);
            if (!e) (void)waitCondLocked(&sess.flushDone, 1000u, &sess);
            sess.readyHead = sess.readyTail = 0u;
            for (uint32_t i = 0; i < sess.opbSlots; ++i) {
                sess.opbWithUser[i] = false;
                sess.opbReadOnly[i] = false;
            }
            queueAllFreeDpb(&sess);
            queueAllFreeOutputSlots(&sess);
            ret = e ? kIOReturnError : kIOReturnSuccess;
        } else if (selector == kPicassoVenusSessionClose) {
            closeSessionLocked(&sess);
            ret = kIOReturnSuccess;
        }
        IOLockUnlock(gV.lock);
        return ret;
    }
};
OSDefineMetaClassAndStructors(PicassoVenusUserClient, IOUserClient)

extern "C" void picasso_venus_start(void) {
    if (__atomic_exchange_n(&gV.started, 1u, __ATOMIC_ACQ_REL)) return;
    gV.lock = IOLockAlloc();
    if (!gV.lock) return;

    void *load = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (load) {
        picasso_venus_static_init();
        OSReturn mr = OSMetaClass::postModLoad(load);
        if (!mr) {
            auto *provider = IOService::getResourceService();
            auto *svc = OSTypeAlloc(PicassoVenus);
            bool ok = svc && svc->init() && provider && svc->attach(provider) && svc->start(provider);
            if (!ok && svc) svc->detach(provider);
            if (svc) svc->release();
            gV.published = ok ? 1u : 0u;
        }
    }
    sysctl_register_oid(&sysctl__kern_venus_stats);

    thread_t t = nullptr;
    if (kernel_thread_start(bootWorker, nullptr, &t) == KERN_SUCCESS) thread_deallocate(t);
    IOLog("PICASSO_VENUS published=%u worker_started=1\n", gV.published);
}
