// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure header-only Stage-1 4K apps_smmu (0x15000000) planner & mapper for
// Picasso venus_ns streams (0x1380/0x60 and 0x1360/0x00) inside [0x40000000, 0x60000000).
#ifndef PICASSO_VENUS_SMMU_H
#define PICASSO_VENUS_SMMU_H
#include <stdint.h>
#include <stddef.h>

enum {
    kVenusSmmuBase         = 0x15000000u,
    kVenusSmmuBytes        = 0x00100000u,
    kVenusSmmuSid0         = 0x1380u,
    kVenusSmmuMask0        = 0x0060u,
    kVenusSmmuSid1         = 0x1360u,
    kVenusSmmuMask1        = 0x0000u,
    kVenusIovaBase         = 0x40000000u, // L1[1], inside qcom,iommu-dma-addr-pool [0x25800000, 0xe0000000)
    kVenusIovaSpan         = 0x20000000u, // 512 MiB window [0x40000000, 0x60000000)
    kVenusIovaL2Count      = 256u,        // 256 * 2 MiB = 512 MiB
    kVenusIovaPages        = kVenusIovaSpan / 4096u, // 131072 pages
};

struct PicassoVenusSmmuPlan {
    uint32_t id[3];
    uint32_t count, banks, pages;
    uint32_t slot[2];
    uint32_t bank;
    uint32_t asid;
    uint32_t actlr;
    int32_t  error;
    const char *phase;
    uint32_t conflictReg;
    uint32_t conflictVal;
};

static inline bool venus_smr_overlaps(uint32_t smr, uint16_t sid, uint16_t mask) {
    if (!(smr >> 31)) return false;
    uint16_t sMask = uint16_t((smr >> 16) & 0x7fffu);
    uint16_t sId = uint16_t(smr & 0x7fffu);
    uint16_t commonCare = uint16_t(~(sMask | mask)) & 0x7fffu;
    return ((sId ^ sid) & commonCare) == 0;
}

template <class Read>
static inline PicassoVenusSmmuPlan picasso_venus_smmu_plan(Read read) {
    PicassoVenusSmmuPlan p = {};
    p.error = -95;
    p.phase = "geometry";
    p.slot[0] = p.slot[1] = p.bank = 0xffffffffu;
    for (unsigned i = 0; i < 3; ++i) p.id[i] = read(0x20u + 4u * i);
    p.count = p.id[0] & 255u;
    p.banks = p.id[1] & 255u;
    p.pages = 1u << (((p.id[1] >> 28) & 7u) + 1u);
    if (!(p.id[0] & (1u << 30)) || !(p.id[0] & (1u << 27)) || (p.id[0] & (1u << 8)) ||
        !(p.id[2] & (1u << 12)) || (p.id[1] >> 31) || !p.count || p.count > 128u ||
        p.banks < 3u || p.banks > 128u || p.pages > 128u ||
        (p.pages + p.banks) * 4096u > 0x100000u || ((p.id[1] >> 16) & 255u) >= p.banks) {
        return p;
    }
    if (read(0u) & 1u) {
        p.phase = "client-disabled";
        p.error = -16;
        return p;
    }
    bool usedBank[128] = {};
    unsigned foundSlots = 0;
    for (unsigned i = 0; i < p.count; ++i) {
        uint32_t smr = read(0x800u + 4u * i);
        uint32_t s2cr = read(0xc00u + 4u * i);
        if (!(smr >> 31)) {
            if (foundSlots < 2u) p.slot[foundSlots++] = i;
            continue;
        }
        if (venus_smr_overlaps(smr, kVenusSmmuSid0, kVenusSmmuMask0) ||
            venus_smr_overlaps(smr, kVenusSmmuSid1, kVenusSmmuMask1)) {
            p.phase = "stream-conflict";
            p.conflictReg = 0x800u + 4u * i;
            p.conflictVal = smr;
            p.error = -16;
            return p;
        }
        if (((s2cr >> 16) & 3u) == 0u && (s2cr & 255u) < 128u) usedBank[s2cr & 255u] = true;
    }
    if (foundSlots < 2u) {
        p.phase = "no-slots";
        p.error = -28;
        return p;
    }
    unsigned s2 = (p.id[1] >> 16) & 255u;
    // Scan above ADSP/low banks (start from bank s2 up to banks-1, preferring lowest idle bank to avoid collision with top-down allocators).
    for (unsigned i = s2; i < p.banks; ++i) {
        unsigned cb = (p.pages + i) * 4096u;
        uint32_t sctlr = read(cb);
        if (usedBank[i] || (sctlr & 1u)) continue;
        p.bank = i;
        p.actlr = read(cb + 4u);
        break;
    }
    if (p.bank == 0xffffffffu) {
        p.phase = "no-idle-bank";
        p.error = -16;
        return p;
    }
    // Find an unused ASID across other context banks (prefer 0x1a0..0x1ff so distinct from ADSP 0x188+).
    for (unsigned cand = 0x1a0u; cand < 0x200u; ++cand) {
        bool busy = false;
        for (unsigned i = s2; i < p.banks; ++i) {
            if (i == p.bank) continue;
            unsigned cb = (p.pages + i) * 4096u;
            if (((read(cb + 0x24u) >> 16) & 255u) == (cand & 255u) ||
                ((read(cb + 0x2cu) >> 16) & 255u) == (cand & 255u) ||
                (read(cb + 0x34u) & 255u) == (cand & 255u)) {
                busy = true;
                break;
            }
        }
        if (!busy) {
            p.asid = cand;
            p.phase = "planned";
            p.error = 0;
            return p;
        }
    }
    p.phase = "no-asid";
    p.error = -16;
    return p;
}

// Init 3-level 4K table structure for 32-bit IOVA [0x40000000, 0x60000000):
//  - l1Va: 4096 bytes (1 page)
//  - l2Va: 4096 bytes (1 page, linked from L1[1])
//  - l3Va: 256 * 4096 bytes = 1 MiB (linked from L2[0..255], leaf PTEs written dynamically)
static inline int picasso_venus_smmu_init_tables(uint64_t *l1Va, uint64_t l1Pa,
    uint64_t *l2Va, uint64_t l2Pa, uint64_t *l3Va, const uint64_t *l3PagePas, unsigned l3Pages) {
    if (!l1Va || !l2Va || !l3Va || !l3PagePas || !l3Pages || l3Pages > kVenusIovaL2Count) return -22;
    if ((l1Pa & 4095ull) || (l2Pa & 4095ull) || l1Pa >= (1ull << 36) || l2Pa >= (1ull << 36)) return -22;
    for (unsigned i = 0; i < 512u; ++i) { l1Va[i] = 0; l2Va[i] = 0; }
    for (unsigned p = 0; p < l3Pages; ++p) {
        if ((l3PagePas[p] & 4095ull) || l3PagePas[p] >= (1ull << 36)) return -22;
        uint64_t *leaf = l3Va + p * 512u;
        for (unsigned j = 0; j < 512u; ++j) leaf[j] = 0;
        l2Va[p] = l3PagePas[p] | 3ull;
    }
    l1Va[kVenusIovaBase >> 30] = l2Pa | 3ull;
    return 0;
}

template <class Read, class Write, class Write64>
static inline int picasso_venus_smmu_program(PicassoVenusSmmuPlan &p, uint64_t l1Pa,
    Read read, Write write, Write64 write64) {
    if (p.error || (l1Pa & 4095ull) || l1Pa >= (1ull << 36)) return -22;
    unsigned cb = (p.pages + p.bank) * 4096u;
    if (read(0u) & 1u) { p.phase = "client-disabled"; return -16; }
    if ((read(0x800u + 4u * p.slot[0]) >> 31) || (read(0x800u + 4u * p.slot[1]) >> 31)) {
        p.phase = "slot-raced"; return -16;
    }
    if (read(cb) & 1u) { p.phase = "bank-raced"; return -16; }

    write(cb, 0u);
    if (read(cb) != 0u) { p.phase = "disable-readback"; return -5; }
    write(0x1800u + 4u * p.bank, 1u);          // CBA2R: AArch64 VA64
    write(0x1000u + 4u * p.bank, 0x1f300u);    // CBAR: S1_TRANS_S2_BYPASS
    write(cb + 0x10u, 0x38011u);               // TCR2: 36-bit PA (IAS=1), AS=16bit, SEP=7
    write(cb + 0x30u, 0x00803519u);            // TCR: T0SZ=25 (39-bit VA), EPD1=1, 4K granule, WB-WA/IS walks
    const uint64_t ttbr0 = (uint64_t(p.asid) << 48) | l1Pa;
    write64(cb + 0x20u, ttbr0);
    write64(cb + 0x28u, 0ULL);                 // TTBR1 disabled (EPD1=1)
    write(cb + 0x38u, 0xf404ff44u);            // MAIR0 matching SM7150/SM7250 reference
    write(cb + 0x3cu, 0u);
    write(cb + 0x58u, 0xffffffffu);            // Clear FSR
    write(cb + 0x610u, p.asid);                // TLBIASID
    write(cb + 0x618u, 0u);                    // TLBIALL
    write(cb + 0x7f0u, 0u);                    // TLBSYNC
    for (unsigned n = 0;; ++n) {
        if (!(read(cb + 0x7f4u) & 1u)) break;
        if (n >= 2000u) { p.phase = "tlb-timeout"; return -60; }
    }
    // Enable SCTLR: M=1, TRE=1, AFE=1, AFFD=0, CFCFG=0, HUPCF=1, non-stalling (no CFIE IRQ storm)
    write(cb, 0x1127u);
    if ((read(cb) & 0xfffu) != 0x127u) { p.phase = "sctlr-readback"; return -5; }

    const uint32_t sids[2]  = { kVenusSmmuSid0, kVenusSmmuSid1 };
    const uint32_t masks[2] = { kVenusSmmuMask0, kVenusSmmuMask1 };
    for (unsigned k = 0; k < 2u; ++k) {
        write(0xc00u + 4u * p.slot[k], p.bank);
        if (read(0xc00u + 4u * p.slot[k]) != p.bank) { p.phase = "s2cr-readback"; return -5; }
        const uint32_t smrVal = 0x80000000u | (masks[k] << 16) | sids[k];
        write(0x800u + 4u * p.slot[k], smrVal);
        if (read(0x800u + 4u * p.slot[k]) != smrVal) { p.phase = "smr-readback"; return -5; }
    }
    write(0x70u, 0u);                          // sTLBGSYNC
    for (unsigned n = 0;; ++n) {
        if (!(read(0x74u) & 1u)) break;
        if (n >= 2000u) { p.phase = "gtlb-timeout"; return -60; }
    }
    p.phase = "active";
    p.error = 0;
    return 0;
}

template <class Read, class Write>
static inline int picasso_venus_smmu_tlbi(const PicassoVenusSmmuPlan &p, Read read, Write write) {
    unsigned cb = (p.pages + p.bank) * 4096u;
    write(cb + 0x610u, p.asid);
    write(cb + 0x7f0u, 0xffffffffu);
    for (unsigned n = 0;; ++n) {
        if (!(read(cb + 0x7f4u) & 1u)) return 0;
        if (n >= 2000u) return -60;
    }
}

static inline uint64_t picasso_venus_smmu_leaf_pte(uint64_t physPage) {
    // Valid 4K page (3), AP=RW_ALL (1<<6), SH=OS (2<<8), AF=1 (1<<10), nG=1 (1<<11), AttrIdx=0 (NC) => 0xe43
    return (physPage & ~4095ull) | 3ull | (1ull << 6) | (2ull << 8) | (1ull << 10) | (1ull << 11);
}

#endif
