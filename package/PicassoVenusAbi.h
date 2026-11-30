// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared user/kernel ABI for PicassoVenus (Qualcomm SM7250 Iris1 / Venus v4).
#ifndef PICASSO_VENUS_ABI_H
#define PICASSO_VENUS_ABI_H
#include <stdint.h>

enum {
    kPicassoVenusAbiVersion = 1,
    kPicassoVenusMemInput = 0,
    kPicassoVenusMemOutput = 1,
    kPicassoVenusMaxOutputSlots = 32,
};

enum PicassoVenusSelector : uint32_t {
    kPicassoVenusGetStatus = 0,
    kPicassoVenusSessionOpen = 1,
    kPicassoVenusSessionDecode = 2,
    kPicassoVenusSessionReleaseSlot = 3,
    kPicassoVenusSessionFlush = 4,
    kPicassoVenusSessionClose = 5,
    kPicassoVenusSessionBindSlot = 6,
};

enum PicassoVenusCodec : uint32_t {
    kPicassoVenusCodecH264 = 1,
    kPicassoVenusCodecHEVC = 2,
    kPicassoVenusCodecVP8  = 3,
    kPicassoVenusCodecVP9  = 4,
};

enum PicassoVenusFlags : uint32_t {
    kPicassoVenusFlagEos         = 1u << 0,
    kPicassoVenusFlagCodecConfig = 1u << 1,
    kPicassoVenusFlagSyncFrame   = 1u << 2,
    kPicassoVenusFlagNoWait      = 1u << 3,
    kPicassoVenusFlagCorrupt     = 1u << 4,
    kPicassoVenusFlagZeroCopy    = 1u << 5,
};

struct PicassoVenusStatus {
    uint32_t version;
    uint32_t ready;
    uint32_t codecsMask;
    uint32_t pllRateMhz;
    uint32_t hwVersion;
    uint32_t hwIrqs;
    uint32_t sessionsOpened;
    uint32_t framesDecoded;
    uint32_t etbCount;
    uint32_t ebdCount;
    uint32_t fbdCount;
    uint32_t smmuFsr;
    int32_t  lastError;
    uint32_t reserved;
    char     fwVersion[128];
};

struct PicassoVenusOpenReq {
    uint32_t version;
    uint32_t codec;       // PicassoVenusCodec
    uint32_t maxWidth;    // aligned capacity for output NV12 slots (0 => 1920)
    uint32_t maxHeight;   // aligned capacity for output NV12 slots (0 => 1088)
    uint32_t outputSlots; // requested OPB slot count (0 => 6, max 8)
    uint32_t reserved;
};

struct PicassoVenusOpenResp {
    uint32_t version;
    uint32_t sessionId;
    uint32_t inputMapBytes;
    uint32_t outputMapBytes;
    uint32_t outputSlots;
    uint32_t slotBytes;
    uint32_t width;
    uint32_t height;
    uint32_t yStride;
    uint32_t yScanlines;
    uint32_t uvOffset;
    uint32_t uvStride;
};

struct PicassoVenusDecodeReq {
    uint32_t inputOffset;   // byte offset inside kPicassoVenusMemInput (must be 4-byte aligned, typically 0)
    uint32_t inputLength;   // valid Annex-B AU bytes (0 allowed with kPicassoVenusFlagEos)
    uint32_t flags;         // PicassoVenusFlags
    uint32_t timeoutMs;     // 0 => 2000ms default when waiting
    uint64_t ptsUs;
};

struct PicassoVenusDecodeResp {
    int32_t  status;        // 0 = ok, -EAGAIN (-35) if no frame yet, <0 error
    uint32_t hasFrame;      // 1 when a decoded frame is present in output slot
    uint32_t slotIndex;     // slot index in kPicassoVenusMemOutput
    uint32_t slotOffset;    // byte offset in kPicassoVenusMemOutput (slotIndex * slotBytes)
    uint32_t filledLen;     // bytes written by Venus
    uint32_t width;         // coded/aligned width
    uint32_t height;        // coded/aligned height
    uint32_t cropW;         // active display width (if <= width)
    uint32_t cropH;         // active display height (if <= height)
    uint32_t yStride;
    uint32_t yScanlines;
    uint32_t uvOffset;      // offset from slot base to UV plane
    uint32_t uvStride;
    uint32_t flags;         // PicassoVenusFlags
    uint32_t picType;
    uint32_t reserved;
    uint64_t ptsUs;
    uint64_t surfaceTag;
};

struct PicassoVenusBindSlotReq {
    uint32_t slotIndex;
    uint32_t length;       // byte size of locked IOSurface (>= slotBytes)
    uint64_t userAddress;  // 4K-aligned userspace VA of locked IOSurface
    uint64_t surfaceTag;   // caller tag (e.g. IOSurfaceID)
};

struct PicassoVenusBindSlotResp {
    int32_t  status;       // 0 on success
    uint32_t boundPages;
};

struct PicassoVenusReleaseReq {
    uint32_t slotIndex;
    uint32_t reserved;
};

struct PicassoVenusFlushReq {
    uint32_t mode;      // 0 = flush all
    uint32_t timeoutMs;
};

#endif
