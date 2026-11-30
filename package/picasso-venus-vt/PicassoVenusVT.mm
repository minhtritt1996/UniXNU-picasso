// SPDX-License-Identifier: BSD-2-Clause-Patent
// VideoToolbox hardware decoder plugin for Qualcomm SM7250 Venus (PicassoVenus).
// Registers 'avc1' (H.264) and 'hvc1' (HEVC) decoders against iOS 16.7.16 (20H392)
// VideoToolbox / CoreMedia ABI verified from H264H8.videodecoder & VideoToolbox.tbd.
#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#import <VideoToolbox/VTDecompressionProperties.h>
#include <IOKit/IOKitLib.h>
#include <IOSurface/IOSurfaceRef.h>
#include <mach/mach.h>
#include <dlfcn.h>
#include <pthread.h>
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <deque>
#include <mutex>
#include <vector>

#include "../PicassoVenusAbi.h"
#include "PicassoVenusBitstream.h"

namespace {

// Verified private CoreMedia / VideoToolbox types & functions (iPhoneOS16.5.sdk .tbd + H264H8 20H392).
typedef CFTypeRef CMBaseObjectRef;
typedef CFTypeRef VTDecoderSessionRef;
typedef const void *CMClassID;
typedef OSStatus (*VTCreateInstanceFn)(CMVideoCodecType codecType, CFAllocatorRef allocator, CMBaseObjectRef *videoDecoderOut);

// Verified against CMBaseClass layout (20H392 H264H8.videodecoder & vtvenus.c:118-129).
struct CMBaseClassV1 {
    CFIndex version;
    size_t derivedStorageSize;
    Boolean (*equal)(CMBaseObjectRef a, CMBaseObjectRef b);
    OSStatus (*invalidate)(CMBaseObjectRef obj);
    void (*finalize)(CMBaseObjectRef obj);
    CFStringRef (*copyDebugDescription)(CMBaseObjectRef obj);
    OSStatus (*copyProperty)(CMBaseObjectRef obj, CFStringRef key, CFAllocatorRef alloc, void *valueOut);
    OSStatus (*setProperty)(CMBaseObjectRef obj, CFStringRef key, CFTypeRef value);
    OSStatus (*notificationBarrier)(CMBaseObjectRef obj);
    const void *protocols;
    void *reserved;
};

// Verified from H264H8.videodecoder __DATA_DIRTY 0x214bff3d0 & vtvenus.c:130-140 (20H392)
struct VTVideoDecoderVTableV3 {
    CFIndex version;
    OSStatus (*startSession)(CMBaseObjectRef dec, VTDecoderSessionRef session, CMFormatDescriptionRef formatDesc);
    OSStatus (*decodeFrame)(CMBaseObjectRef dec, void *frameRefCon, CMSampleBufferRef sampleBuffer,
                            VTDecodeFrameFlags decodeFlags, VTDecodeInfoFlags *infoFlagsOut);
    OSStatus (*copySupportedPropertyDictionary)(CMBaseObjectRef dec, CFDictionaryRef *supportedPropertiesOut);
    OSStatus (*setProperties)(CMBaseObjectRef dec, CFDictionaryRef properties);
    OSStatus (*copySerializableProperties)(CMBaseObjectRef dec, CFDictionaryRef *propertiesOut);
    Boolean (*canAcceptFormatDescription)(CMBaseObjectRef dec, CMFormatDescriptionRef formatDesc);
    OSStatus (*finishDelayedFrames)(CMBaseObjectRef dec);
    void *startTileSession;
    void *decodeTile;
};

struct CMBaseVTableSpec {
    uintptr_t version;
    const CMBaseClassV1 *baseClass;
    const VTVideoDecoderVTableV3 *decoderVTable;
};

struct PendingRef {
    uint64_t tag;
    void *refCon;
};

struct VenusDecoderStorage {
    VTDecoderSessionRef session;
    CMFormatDescriptionRef formatDesc;
    CVPixelBufferPoolRef pixelPool;
    CMVideoCodecType codecType;
    uint32_t width;
    uint32_t height;
    uint8_t nalLenSize;
    bool isHevc;
    bool initialized;
    bool invalidated;
    bool sentConfig;
    uint32_t frameCounter;
    uint32_t emittedCount;

    io_connect_t conn;
    mach_vm_address_t inMapAddr;
    mach_vm_size_t inMapSize;
    mach_vm_address_t outMapAddr;
    mach_vm_size_t outMapSize;
    PicassoVenusOpenResp openInfo;

    std::vector<uint8_t> *configAnnexB;
    std::vector<uint8_t> *scratchAnnexB;
    std::vector<uint8_t> *scratchRaw;
    std::deque<PendingRef> *pendingRefCons;
    std::mutex *lock;

    CVPixelBufferRef boundPbs[kPicassoVenusMaxOutputSlots];
    uint64_t         boundTags[kPicassoVenusMaxOutputSlots];
    uint32_t         boundCount;
};

static void *popPendingRefLocked(VenusDecoderStorage *s, uint64_t tag, void *fallback) {
    if (!s || !s->pendingRefCons || s->pendingRefCons->empty()) return fallback;
    if (tag) {
        for (auto it = s->pendingRefCons->begin(); it != s->pendingRefCons->end(); ++it) {
            if (it->tag == tag) {
                void *ref = it->refCon;
                s->pendingRefCons->erase(it);
                return ref;
            }
        }
    }
    void *ref = s->pendingRefCons->front().refCon;
    s->pendingRefCons->pop_front();
    return ref;
}

// Dynamic symbol table resolved once via dlsym against loaded CoreMedia/VideoToolbox.
struct VtApi {
    dispatch_once_t once;
    bool ok;
    OSStatus (*CMDerivedObjectCreate)(CFAllocatorRef, const CMBaseVTableSpec *, CMClassID, CMBaseObjectRef *);
    void *(*CMBaseObjectGetDerivedStorage)(CMBaseObjectRef);
    CMClassID (*VTVideoDecoderGetClassID)(void);
    void (*VTRegisterVideoDecoder)(CMVideoCodecType, VTCreateInstanceFn);
    OSStatus (*VTRegisterVideoDecoderWithInfo)(CMVideoCodecType, CFDictionaryRef, VTCreateInstanceFn);
    OSStatus (*VTDecoderSessionSetPixelBufferAttributes)(VTDecoderSessionRef, CFDictionaryRef);
    CVPixelBufferPoolRef (*VTDecoderSessionGetPixelBufferPool)(VTDecoderSessionRef);
    OSStatus (*VTDecoderSessionEmitDecodedFrame)(VTDecoderSessionRef, void *frameRefCon, OSStatus, VTDecodeInfoFlags, CVImageBufferRef);
};

static VtApi gApi;

static void initApi() {
    dispatch_once(&gApi.once, ^{
        gApi.CMDerivedObjectCreate = reinterpret_cast<decltype(gApi.CMDerivedObjectCreate)>(
            dlsym(RTLD_DEFAULT, "CMDerivedObjectCreate"));
        gApi.CMBaseObjectGetDerivedStorage = reinterpret_cast<decltype(gApi.CMBaseObjectGetDerivedStorage)>(
            dlsym(RTLD_DEFAULT, "CMBaseObjectGetDerivedStorage"));
        gApi.VTVideoDecoderGetClassID = reinterpret_cast<decltype(gApi.VTVideoDecoderGetClassID)>(
            dlsym(RTLD_DEFAULT, "VTVideoDecoderGetClassID"));
        gApi.VTRegisterVideoDecoder = reinterpret_cast<decltype(gApi.VTRegisterVideoDecoder)>(
            dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoder"));
        gApi.VTRegisterVideoDecoderWithInfo = reinterpret_cast<decltype(gApi.VTRegisterVideoDecoderWithInfo)>(
            dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoderWithInfo"));
        gApi.VTDecoderSessionSetPixelBufferAttributes = reinterpret_cast<decltype(gApi.VTDecoderSessionSetPixelBufferAttributes)>(
            dlsym(RTLD_DEFAULT, "VTDecoderSessionSetPixelBufferAttributes"));
        gApi.VTDecoderSessionGetPixelBufferPool = reinterpret_cast<decltype(gApi.VTDecoderSessionGetPixelBufferPool)>(
            dlsym(RTLD_DEFAULT, "VTDecoderSessionGetPixelBufferPool"));
        gApi.VTDecoderSessionEmitDecodedFrame = reinterpret_cast<decltype(gApi.VTDecoderSessionEmitDecodedFrame)>(
            dlsym(RTLD_DEFAULT, "VTDecoderSessionEmitDecodedFrame"));

        gApi.ok = gApi.CMDerivedObjectCreate && gApi.CMBaseObjectGetDerivedStorage &&
                  gApi.VTVideoDecoderGetClassID &&
                  (gApi.VTRegisterVideoDecoder || gApi.VTRegisterVideoDecoderWithInfo) &&
                  gApi.VTDecoderSessionSetPixelBufferAttributes &&
                  gApi.VTDecoderSessionEmitDecodedFrame;
    });
}

static void releaseSessionResourcesLocked(VenusDecoderStorage *s) {
    if (!s) return;
    for (uint32_t i = 0; i < kPicassoVenusMaxOutputSlots; ++i) {
        if (s->boundPbs[i]) {
            CVPixelBufferUnlockBaseAddress(s->boundPbs[i], 0);
            CVPixelBufferRelease(s->boundPbs[i]);
            s->boundPbs[i] = nullptr;
            s->boundTags[i] = 0;
        }
    }
    s->boundCount = 0;
    if (s->conn) {
        if (s->inMapAddr) {
            IOConnectUnmapMemory(s->conn, kPicassoVenusMemInput, mach_task_self(), s->inMapAddr);
            s->inMapAddr = 0;
            s->inMapSize = 0;
        }
        if (s->outMapAddr) {
            IOConnectUnmapMemory(s->conn, kPicassoVenusMemOutput, mach_task_self(), s->outMapAddr);
            s->outMapAddr = 0;
            s->outMapSize = 0;
        }
        IOConnectCallStructMethod(s->conn, kPicassoVenusSessionClose, nullptr, 0, nullptr, nullptr);
        IOServiceClose(s->conn);
        s->conn = 0;
    }
    if (s->pixelPool) {
        CFRelease(s->pixelPool);
        s->pixelPool = nullptr;
    }
    if (s->formatDesc) {
        CFRelease(s->formatDesc);
        s->formatDesc = nullptr;
    }
    s->session = nullptr;
    s->initialized = false;
}

static OSStatus venusInvalidate(CMBaseObjectRef obj) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(obj));
    if (!s) return kVTInvalidSessionErr;
    if (s->lock) {
        std::lock_guard<std::mutex> guard(*s->lock);
        s->invalidated = true;
        if (s->pendingRefCons) s->pendingRefCons->clear();
        releaseSessionResourcesLocked(s);
    } else {
        s->invalidated = true;
        releaseSessionResourcesLocked(s);
    }
    return noErr;
}

static void venusFinalize(CMBaseObjectRef obj) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(obj));
    if (!s) return;
    if (s->lock) {
        {
            std::lock_guard<std::mutex> guard(*s->lock);
            s->invalidated = true;
            releaseSessionResourcesLocked(s);
        }
        delete s->lock;
        s->lock = nullptr;
    } else {
        releaseSessionResourcesLocked(s);
    }
    delete s->configAnnexB;
    s->configAnnexB = nullptr;
    delete s->scratchAnnexB;
    s->scratchAnnexB = nullptr;
    delete s->scratchRaw;
    s->scratchRaw = nullptr;
    delete s->pendingRefCons;
    s->pendingRefCons = nullptr;
}

static CFStringRef venusCopyDebugDesc(CMBaseObjectRef obj) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(obj));
    if (!s) return CFSTR("<PicassoVenusVT invalid>");
    return CFStringCreateWithFormat(kCFAllocatorDefault, nullptr,
        CFSTR("<PicassoVenusVT %p codec=%.4s %ux%u>"),
        obj, reinterpret_cast<const char *>(&s->codecType), s->width, s->height);
}

static OSStatus venusCopyProperty(CMBaseObjectRef obj, CFStringRef key, CFAllocatorRef alloc, void *valueOut) {
    (void)obj;
    if (!key) return kVTParameterErr;
    if (CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoDecoder"))) {
        if (valueOut) *static_cast<CFTypeRef *>(valueOut) = CFRetain(kCFBooleanTrue);
        return noErr;
    }
    if (CFEqual(key, CFSTR("EnableVideoToolboxQoS")) || CFEqual(key, CFSTR("RealTime"))) {
        if (valueOut) *static_cast<CFTypeRef *>(valueOut) = CFRetain(kCFBooleanTrue);
        return noErr;
    }
    if (CFEqual(key, CFSTR("MaximizePowerEfficiency"))) {
        if (valueOut) *static_cast<CFTypeRef *>(valueOut) = CFRetain(kCFBooleanFalse);
        return noErr;
    }
    if (CFEqual(key, CFSTR("NumberOfFramesBeingDecoded"))) {
        if (valueOut) {
            int zero = 0;
            *static_cast<CFTypeRef *>(valueOut) = CFNumberCreate(alloc ? alloc : kCFAllocatorDefault, kCFNumberIntType, &zero);
        }
        return noErr;
    }
    return kVTPropertyNotSupportedErr;
}

static OSStatus venusSetProperty(CMBaseObjectRef obj, CFStringRef key, CFTypeRef value) {
    (void)obj; (void)value;
    if (!key) return kVTParameterErr;
    if (CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoDecoder")) ||
        CFEqual(key, CFSTR("NumberOfFramesBeingDecoded"))) {
        return kVTPropertyReadOnlyErr;
    }
    if (CFEqual(key, CFSTR("RealTime")) ||
        CFEqual(key, CFSTR("EnableVideoToolboxQoS")) ||
        CFEqual(key, CFSTR("MaximizePowerEfficiency")) ||
        CFEqual(key, CFSTR("ThreadCount")) ||
        CFEqual(key, CFSTR("ReducedResolutionDecode")) ||
        CFEqual(key, CFSTR("PixelTransferProperties"))) {
        return noErr;
    }
    return kVTPropertyNotSupportedErr;
}

static OSStatus venusCopySupportedPropDict(CMBaseObjectRef dec, CFDictionaryRef *outDict) {
    (void)dec;
    if (!outDict) return kVTParameterErr;
    static CFDictionaryRef sDict = nullptr;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSDictionary *roSpec = @{ @"PropertyReadWriteStatus": @"ReadOnly" };
        NSDictionary *rwSpec = @{};
        NSDictionary *d = @{
            @"UsingHardwareAcceleratedVideoDecoder": roSpec,
            @"NumberOfFramesBeingDecoded": roSpec,
            @"EnableVideoToolboxQoS": rwSpec,
            @"RealTime": rwSpec,
            @"MaximizePowerEfficiency": rwSpec,
            @"ThreadCount": rwSpec,
            @"ReducedResolutionDecode": rwSpec,
            @"PixelTransferProperties": rwSpec,
        };
        sDict = static_cast<CFDictionaryRef>(CFRetain((__bridge CFDictionaryRef)d));
    });
    *outDict = static_cast<CFDictionaryRef>(CFRetain(sDict));
    return noErr;
}

static bool extractConfigFromFormatDesc(CMFormatDescriptionRef fmt, bool isHevc,
                                        std::vector<uint8_t> &outAnnexB, uint8_t &outNalLenSize) {
    outAnnexB.clear();
    outNalLenSize = 4u;
    CFDictionaryRef extAtoms = static_cast<CFDictionaryRef>(
        CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
    if (extAtoms && CFGetTypeID(extAtoms) == CFDictionaryGetTypeID()) {
        CFStringRef atomKey = isHevc ? CFSTR("hvcC") : CFSTR("avcC");
        CFDataRef atom = static_cast<CFDataRef>(CFDictionaryGetValue(extAtoms, atomKey));
        if (atom && CFGetTypeID(atom) == CFDataGetTypeID()) {
            const uint8_t *bytes = CFDataGetBytePtr(atom);
            size_t len = static_cast<size_t>(CFDataGetLength(atom));
            if (isHevc ? venus_convert_hvcc_extradata(bytes, len, outAnnexB, &outNalLenSize)
                       : venus_convert_avcc_extradata(bytes, len, outAnnexB, &outNalLenSize)) {
                return true;
            }
        }
    }
    // Fallback to CoreMedia parameter set accessors.
    size_t count = 0;
    int nalHdrLen = 4;
    if (isHevc) {
        if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, nullptr, nullptr, &count, &nalHdrLen) == noErr && count > 0) {
            for (size_t i = 0; i < count; ++i) {
                const uint8_t *ptr = nullptr;
                size_t sz = 0;
                if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &ptr, &sz, nullptr, nullptr) == noErr && ptr && sz)
                    venus_append_startcode_nal(outAnnexB, ptr, sz);
            }
            if (nalHdrLen == 1 || nalHdrLen == 2 || nalHdrLen == 4) outNalLenSize = static_cast<uint8_t>(nalHdrLen);
        }
    } else {
        if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, nullptr, nullptr, &count, &nalHdrLen) == noErr && count > 0) {
            for (size_t i = 0; i < count; ++i) {
                const uint8_t *ptr = nullptr;
                size_t sz = 0;
                if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &ptr, &sz, nullptr, nullptr) == noErr && ptr && sz)
                    venus_append_startcode_nal(outAnnexB, ptr, sz);
            }
            if (nalHdrLen == 1 || nalHdrLen == 2 || nalHdrLen == 4) outNalLenSize = static_cast<uint8_t>(nalHdrLen);
        }
    }
    return !outAnnexB.empty();
}

static bool venusH264FormatSupported(CMFormatDescriptionRef formatDesc) {
    CFDataRef avcC = (CFDataRef)CMFormatDescriptionGetExtension(formatDesc, CFSTR("avcC"));
    if (!avcC) {
        CFTypeRef atoms = CMFormatDescriptionGetExtension(formatDesc, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
        if (atoms && CFGetTypeID(atoms) == CFDictionaryGetTypeID())
            avcC = (CFDataRef)CFDictionaryGetValue((CFDictionaryRef)atoms, CFSTR("avcC"));
    }
    if (!avcC || CFGetTypeID(avcC) != CFDataGetTypeID() || CFDataGetLength(avcC) < 4) return true;
    const uint8_t *d = CFDataGetBytePtr(avcC);
    switch (d[1]) {
        /* High 10, High 4:2:2, High 4:4:4 and the scalable/3D profiles are outside this Venus port's NV12 Main/High 8-bit path. */
        case 44: case 83: case 86: case 110: case 118: case 122: case 128: case 134: case 135: case 138: case 139: case 244:
            return false;
        default:
            return true;
    }
}

static bool venusHevcFormatSupported(CMFormatDescriptionRef formatDesc) {
    CFDataRef hvcC = (CFDataRef)CMFormatDescriptionGetExtension(formatDesc, CFSTR("hvcC"));
    if (!hvcC) {
        CFTypeRef atoms = CMFormatDescriptionGetExtension(formatDesc, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
        if (atoms && CFGetTypeID(atoms) == CFDictionaryGetTypeID())
            hvcC = (CFDataRef)CFDictionaryGetValue((CFDictionaryRef)atoms, CFSTR("hvcC"));
    }
    if (!hvcC || CFGetTypeID(hvcC) != CFDataGetTypeID() || CFDataGetLength(hvcC) < 23) return true;
    const uint8_t *d = CFDataGetBytePtr(hvcC);
    unsigned profile = d[1] & 0x1f;
    uint32_t compat = venus_be32(d + 2);
    bool mainCompatible = profile == 1 || profile == 3 || (compat & (1u << 30)) || (compat & (1u << 28));
    unsigned chroma = d[16] & 3u;
    unsigned depthY = (d[17] & 7u) + 8u;
    unsigned depthC = (d[18] & 7u) + 8u;
    return mainCompatible && chroma == 1 && depthY == 8 && depthC == 8;
}

static OSStatus venusStartSession(CMBaseObjectRef dec, VTDecoderSessionRef session, CMFormatDescriptionRef formatDesc) {
    const bool dbg = getenv("VENUS_VT_DEBUG") != nullptr;
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(dec));
    if (dbg) fprintf(stderr, "VENUS_VT startSession dec=%p s=%p sess=%p fmt=%p\n", dec, s, session, formatDesc);
    if (!s || !s->lock || !session || !formatDesc) return kVTParameterErr;

    std::lock_guard<std::mutex> guard(*s->lock);
    if (s->invalidated) return kVTInvalidSessionErr;

    releaseSessionResourcesLocked(s);

    CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(formatDesc);
    if (dims.width <= 0 || dims.height <= 0 || dims.width > 4096 || dims.height > 2176) {
        if (dbg) fprintf(stderr, "VENUS_VT bad dims %dx%d\n", dims.width, dims.height);
        return kVTVideoDecoderUnsupportedDataFormatErr;
    }
    bool formatOk = s->isHevc ? venusHevcFormatSupported(formatDesc) : venusH264FormatSupported(formatDesc);
    if (!formatOk) {
        if (dbg) fprintf(stderr, "VENUS_VT unsupported stream profile/chroma/depth codec=%s\n", s->isHevc ? "hevc" : "h264");
        return kVTVideoDecoderUnsupportedDataFormatErr;
    }
    s->width = static_cast<uint32_t>(dims.width);
    s->height = static_cast<uint32_t>(dims.height);
    s->session = session;
    s->formatDesc = static_cast<CMFormatDescriptionRef>(CFRetain(formatDesc));
    s->sentConfig = false;
    s->frameCounter = 0;
    s->emittedCount = 0;
    if (s->pendingRefCons) s->pendingRefCons->clear();

    if (s->configAnnexB) {
        (void)extractConfigFromFormatDesc(formatDesc, s->isHevc, *s->configAnnexB, s->nalLenSize);
    }

    io_service_t svc = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("PicassoVenus"));
    if (!svc) {
        if (dbg) fprintf(stderr, "VENUS_VT IOServiceGetMatchingService failed\n");
        releaseSessionResourcesLocked(s);
        return kVTVideoDecoderNotAvailableNowErr;
    }
    io_connect_t conn = 0;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !conn) {
        if (dbg) fprintf(stderr, "VENUS_VT IOServiceOpen failed kr=%x\n", kr);
        releaseSessionResourcesLocked(s);
        return kVTVideoDecoderNotAvailableNowErr;
    }
    s->conn = conn;

    PicassoVenusStatus st = {};
    size_t stSz = sizeof(st);
    kr = IOConnectCallStructMethod(conn, kPicassoVenusGetStatus, nullptr, 0, &st, &stSz);
    if (kr != KERN_SUCCESS || !st.ready) {
        if (dbg) fprintf(stderr, "VENUS_VT GetStatus failed kr=%x ready=%u\n", kr, st.ready);
        releaseSessionResourcesLocked(s);
        return kVTVideoDecoderNotAvailableNowErr;
    }

    PicassoVenusOpenReq oreq = {};
    oreq.version = kPicassoVenusAbiVersion;
    oreq.codec = s->isHevc ? kPicassoVenusCodecHEVC : kPicassoVenusCodecH264;
    oreq.maxWidth = s->width;
    oreq.maxHeight = s->height;
    oreq.outputSlots = 0u;
    size_t orspSz = sizeof(s->openInfo);
    kr = IOConnectCallStructMethod(conn, kPicassoVenusSessionOpen, &oreq, sizeof(oreq), &s->openInfo, &orspSz);
    if (kr != KERN_SUCCESS) {
        if (dbg) fprintf(stderr, "VENUS_VT SessionOpen failed kr=%x\n", kr);
        releaseSessionResourcesLocked(s);
        return kVTVideoDecoderMalfunctionErr;
    }

    kr = IOConnectMapMemory(conn, kPicassoVenusMemInput, mach_task_self(), &s->inMapAddr, &s->inMapSize, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || !s->inMapAddr) {
        if (dbg) fprintf(stderr, "VENUS_VT MapInput failed kr=%x\n", kr);
        releaseSessionResourcesLocked(s);
        return kVTAllocationFailedErr;
    }
    kr = IOConnectMapMemory(conn, kPicassoVenusMemOutput, mach_task_self(), &s->outMapAddr, &s->outMapSize, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || !s->outMapAddr) {
        if (dbg) fprintf(stderr, "VENUS_VT MapOutput failed kr=%x\n", kr);
        releaseSessionResourcesLocked(s);
        return kVTAllocationFailedErr;
    }

    NSDictionary *pbAttrs = @{
        (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (id)kCVPixelBufferWidthKey: @(s->width),
        (id)kCVPixelBufferHeightKey: @(s->height),
        (id)kCVPixelBufferBytesPerRowAlignmentKey: @64,
        (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (id)kCVPixelBufferMetalCompatibilityKey: @YES,
    };
    OSStatus attrErr = gApi.VTDecoderSessionSetPixelBufferAttributes(session, (__bridge CFDictionaryRef)pbAttrs);
    if (attrErr != noErr) {
        if (dbg) fprintf(stderr, "VENUS_VT SetPixelBufferAttributes failed err=%d\n", (int)attrErr);
        releaseSessionResourcesLocked(s);
        return attrErr;
    }
    if (gApi.VTDecoderSessionGetPixelBufferPool) {
        CVPixelBufferPoolRef pool = gApi.VTDecoderSessionGetPixelBufferPool(session);
        if (pool) {
            CFRetain(pool);
            s->pixelPool = pool;
        }
    }
    if (!s->pixelPool) {
        CVPixelBufferPoolRef explicitPool = nullptr;
        NSDictionary *poolAttrs = @{
            (id)kCVPixelBufferPoolMinimumBufferCountKey: @8,
        };
        if (CVPixelBufferPoolCreate(kCFAllocatorDefault, (__bridge CFDictionaryRef)poolAttrs,
                                    (__bridge CFDictionaryRef)pbAttrs, &explicitPool) == kCVReturnSuccess && explicitPool) {
            s->pixelPool = explicitPool;
        }
    }

    s->initialized = true;
    return noErr;
}

static CVPixelBufferRef createNV12IOSurfacePixelBuffer(uint32_t w, uint32_t h) {
    if (!w || !h) return nullptr;
    const uint32_t yStride = (w + 63u) & ~63u;
    const uint32_t uvStride = yStride;
    const uint32_t yScanlines = (h + 1u) & ~1u;
    const uint32_t uvHeight = (h + 1u) >> 1u;
    const uint32_t uvPlaneWidth = (w + 1u) >> 1u;
    const uint32_t yBytes = yStride * yScanlines;
    const uint32_t uvBytes = uvStride * uvHeight;
    const uint32_t allocBytes = (yBytes + uvBytes + 16383u) & ~16383u;

    NSDictionary *plane0 = @{
        (__bridge id)kIOSurfacePlaneWidth: @(w),
        (__bridge id)kIOSurfacePlaneHeight: @(h),
        (__bridge id)kIOSurfacePlaneBytesPerRow: @(yStride),
        (__bridge id)kIOSurfacePlaneOffset: @(0),
        (__bridge id)kIOSurfacePlaneSize: @(yBytes),
        (__bridge id)kIOSurfacePlaneBytesPerElement: @(1),
    };
    NSDictionary *plane1 = @{
        (__bridge id)kIOSurfacePlaneWidth: @(uvPlaneWidth),
        (__bridge id)kIOSurfacePlaneHeight: @(uvHeight),
        (__bridge id)kIOSurfacePlaneBytesPerRow: @(uvStride),
        (__bridge id)kIOSurfacePlaneOffset: @(yBytes),
        (__bridge id)kIOSurfacePlaneSize: @(allocBytes - yBytes),
        (__bridge id)kIOSurfacePlaneBytesPerElement: @(2),
    };
    NSDictionary *props = @{
        (__bridge id)kIOSurfaceWidth: @(w),
        (__bridge id)kIOSurfaceHeight: @(h),
        (__bridge id)kIOSurfacePixelFormat: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (__bridge id)kIOSurfaceAllocSize: @(allocBytes),
        (__bridge id)kIOSurfacePlaneInfo: @[plane0, plane1],
    };
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!surface) return nullptr;
    CVPixelBufferRef pb = nullptr;
    CVReturn ret = CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, surface, nullptr, &pb);
    CFRelease(surface);
    if (ret != kCVReturnSuccess || !pb) return nullptr;
    return pb;
}

static CVPixelBufferRef createVenusMatchedIOSurfacePixelBuffer(uint32_t w, uint32_t h,
                                                                uint32_t yStride, uint32_t uvOffset,
                                                                uint32_t uvStride, uint32_t slotBytes) {
    if (!w || !h || !yStride || !uvStride || !uvOffset || slotBytes <= uvOffset) return nullptr;
    const uint32_t uvPlaneWidth = (w + 1u) >> 1u;
    const uint32_t uvHeight = (h + 1u) >> 1u;
    NSDictionary *plane0 = @{
        (__bridge id)kIOSurfacePlaneWidth: @(w),
        (__bridge id)kIOSurfacePlaneHeight: @(h),
        (__bridge id)kIOSurfacePlaneBytesPerRow: @(yStride),
        (__bridge id)kIOSurfacePlaneOffset: @(0),
        (__bridge id)kIOSurfacePlaneSize: @(uvOffset),
        (__bridge id)kIOSurfacePlaneBytesPerElement: @(1),
    };
    NSDictionary *plane1 = @{
        (__bridge id)kIOSurfacePlaneWidth: @(uvPlaneWidth),
        (__bridge id)kIOSurfacePlaneHeight: @(uvHeight),
        (__bridge id)kIOSurfacePlaneBytesPerRow: @(uvStride),
        (__bridge id)kIOSurfacePlaneOffset: @(uvOffset),
        (__bridge id)kIOSurfacePlaneSize: @(slotBytes - uvOffset),
        (__bridge id)kIOSurfacePlaneBytesPerElement: @(2),
    };
    NSDictionary *props = @{
        (__bridge id)kIOSurfaceWidth: @(w),
        (__bridge id)kIOSurfaceHeight: @(h),
        (__bridge id)kIOSurfacePixelFormat: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (__bridge id)kIOSurfaceAllocSize: @(slotBytes),
        (__bridge id)kIOSurfacePlaneInfo: @[plane0, plane1],
    };
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!surface) return nullptr;
    CVPixelBufferRef pb = nullptr;
    CVReturn ret = CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, surface, nullptr, &pb);
    CFRelease(surface);
    if (ret != kCVReturnSuccess || !pb) return nullptr;
    return pb;
}

static bool tryBindFreshSurfaceSlotLocked(VenusDecoderStorage *s, uint32_t slot,
                                          uint32_t w, uint32_t h, uint32_t yStride,
                                          uint32_t uvOffset, uint32_t uvStride) {
    if (!s || !s->conn || slot >= kPicassoVenusMaxOutputSlots || slot >= s->openInfo.outputSlots) return false;
    if (s->boundCount >= 8u || s->boundPbs[slot]) return false;
    if (!w || !h || !yStride || !uvStride || !uvOffset || s->openInfo.slotBytes <= uvOffset) return false;

    auto validatePb = [&](CVPixelBufferRef cand, IOSurfaceRef *outIos, uintptr_t *outYBase, size_t *outAllocSz) -> bool {
        if (!cand) return false;
        IOSurfaceRef ios = CVPixelBufferGetIOSurface(cand);
        if (!ios) return false;
        if (CVPixelBufferLockBaseAddress(cand, 0) != kCVReturnSuccess) return false;
        uintptr_t yBase = reinterpret_cast<uintptr_t>(CVPixelBufferGetBaseAddressOfPlane(cand, 0));
        uintptr_t uvBase = reinterpret_cast<uintptr_t>(CVPixelBufferGetBaseAddressOfPlane(cand, 1));
        size_t gotYStride = CVPixelBufferGetBytesPerRowOfPlane(cand, 0);
        size_t gotUvStride = CVPixelBufferGetBytesPerRowOfPlane(cand, 1);
        size_t allocSz = IOSurfaceGetAllocSize(ios);
        bool ok = yBase && uvBase > yBase && ((yBase & 4095u) == 0u) &&
                  gotYStride == yStride && gotUvStride == uvStride &&
                  (uvBase - yBase) == uvOffset && allocSz >= s->openInfo.slotBytes;
        if (!ok) {
            CVPixelBufferUnlockBaseAddress(cand, 0);
            return false;
        }
        *outIos = ios;
        *outYBase = yBase;
        *outAllocSz = allocSz;
        return true;
    };

    CVPixelBufferRef pb = nullptr;
    IOSurfaceRef ios = nullptr;
    uintptr_t yBase = 0;
    size_t allocSz = 0;

    if (gApi.VTDecoderSessionGetPixelBufferPool) {
        CVPixelBufferPoolRef livePool = gApi.VTDecoderSessionGetPixelBufferPool(s->session);
        if (livePool) (void)CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, livePool, &pb);
    }
    if (!pb && s->pixelPool) {
        (void)CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, s->pixelPool, &pb);
    }
    if (pb && !validatePb(pb, &ios, &yBase, &allocSz)) {
        CVPixelBufferRelease(pb);
        pb = nullptr;
    }
    if (!pb) {
        pb = createVenusMatchedIOSurfacePixelBuffer(w, h, yStride, uvOffset, uvStride, s->openInfo.slotBytes);
        if (!pb || !validatePb(pb, &ios, &yBase, &allocSz)) {
            if (pb) CVPixelBufferRelease(pb);
            return false;
        }
    }

    uint64_t tag = static_cast<uint64_t>(IOSurfaceGetID(ios));
    if (!tag) tag = static_cast<uint64_t>(yBase);
    PicassoVenusBindSlotReq req = {};
    req.slotIndex = slot;
    req.length = static_cast<uint32_t>(allocSz);
    req.userAddress = static_cast<uint64_t>(yBase);
    req.surfaceTag = tag;
    PicassoVenusBindSlotResp resp = {};
    size_t respSz = sizeof(resp);
    kern_return_t kr = IOConnectCallStructMethod(s->conn, kPicassoVenusSessionBindSlot, &req, sizeof(req), &resp, &respSz);
    if (kr != KERN_SUCCESS || resp.status != 0) {
        CVPixelBufferUnlockBaseAddress(pb, 0);
        CVPixelBufferRelease(pb);
        return false;
    }
    s->boundPbs[slot] = pb;
    s->boundTags[slot] = tag;
    ++s->boundCount;
    return true;
}

static bool emitSlotFrame(VenusDecoderStorage *s, void *frameRefCon, const PicassoVenusDecodeResp &dr,
                          VTDecodeFrameFlags decodeFlags, VTDecodeInfoFlags *infoFlagsOut) {
    if (!dr.hasFrame || !dr.filledLen || (dr.flags & kPicassoVenusFlagEos)) return false;

    const uint32_t w = dr.cropW ? dr.cropW : (dr.width ? dr.width : s->width);
    const uint32_t h = dr.cropH ? dr.cropH : (dr.height ? dr.height : s->height);
    const uint8_t *slotPtr = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(s->outMapAddr)) + dr.slotOffset;
    const size_t avail = dr.slotOffset < s->outMapSize ? static_cast<size_t>(s->outMapSize - dr.slotOffset) : 0u;

    CVPixelBufferRef pb = nullptr;
    bool zeroCopyHit = (dr.flags & kPicassoVenusFlagZeroCopy) &&
                       dr.slotIndex < kPicassoVenusMaxOutputSlots &&
                       s->boundPbs[dr.slotIndex] &&
                       s->boundTags[dr.slotIndex] == dr.surfaceTag;
    if (zeroCopyHit) {
        pb = s->boundPbs[dr.slotIndex];
        s->boundPbs[dr.slotIndex] = nullptr;
        s->boundTags[dr.slotIndex] = 0;
        if (s->boundCount > 0) --s->boundCount;
        CVPixelBufferUnlockBaseAddress(pb, 0);
        if (decodeFlags & kVTDecodeFrame_DoNotOutputFrame) {
            CVPixelBufferRelease(pb);
            pb = nullptr;
        }
    } else if (!(decodeFlags & kVTDecodeFrame_DoNotOutputFrame) && avail > 0 && w > 0 && h > 0) {
        const bool dbg = getenv("VENUS_VT_DEBUG") != nullptr;
        CVReturn poolRet = -1, createRet = -1, lockRet = -1;
        bool copyOk = false;
        size_t pbW = 0, pbH = 0, dstYStride = 0, dstUvStride = 0;
        uint8_t *dstY = nullptr, *dstUV = nullptr;
        bool fromPool = false;
        if (gApi.VTDecoderSessionGetPixelBufferPool) {
            CVPixelBufferPoolRef livePool = gApi.VTDecoderSessionGetPixelBufferPool(s->session);
            if (livePool) {
                poolRet = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, livePool, &pb);
                if (pb && CVPixelBufferGetIOSurface(pb) != nullptr) {
                    fromPool = true;
                } else if (pb) {
                    CVPixelBufferRelease(pb);
                    pb = nullptr;
                }
            }
        }
        if (!pb && s->pixelPool) {
            poolRet = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, s->pixelPool, &pb);
            if (pb && CVPixelBufferGetIOSurface(pb) == nullptr) {
                CVPixelBufferRelease(pb);
                pb = nullptr;
            }
        }
        if (!pb) {
            pb = createNV12IOSurfacePixelBuffer(w, h);
        }
        if (!pb) {
            NSDictionary *iosurf = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{}, (id)kCVPixelBufferMetalCompatibilityKey: @YES };
            createRet = CVPixelBufferCreate(kCFAllocatorDefault, w, h,
                                            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                            (__bridge CFDictionaryRef)iosurf, &pb);
        }
        if (pb) {
            lockRet = CVPixelBufferLockBaseAddress(pb, 0);
            if (lockRet == kCVReturnSuccess) {
                dstY = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
                dstUV = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
                dstYStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
                dstUvStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
                pbW = CVPixelBufferGetWidth(pb);
                pbH = CVPixelBufferGetHeight(pb);
                uint32_t copyW = w <= pbW ? w : static_cast<uint32_t>(pbW);
                uint32_t copyH = h <= pbH ? h : static_cast<uint32_t>(pbH);
                copyOk = venus_copy_nv12_planes(slotPtr, avail, dr.yStride, dr.uvOffset, dr.uvStride,
                                                copyW, copyH, dstY, dstYStride, pbH, dstUV, dstUvStride, (pbH + 1) >> 1);
                uint8_t y0 = (copyOk && dstY) ? dstY[0] : 0;
                uint8_t uv0 = (copyOk && dstUV) ? dstUV[0] : 0;
                CVPixelBufferUnlockBaseAddress(pb, 0);
                if (!copyOk) {
                    CVPixelBufferRelease(pb);
                    pb = nullptr;
                } else {
                    const bool hd = (w * h) >= (1280u * 720u);
                    CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey,
                                          hd ? kCVImageBufferYCbCrMatrix_ITU_R_709_2 : kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                                          kCVAttachmentMode_ShouldPropagate);
                    CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey,
                                          hd ? kCVImageBufferColorPrimaries_ITU_R_709_2 : kCVImageBufferColorPrimaries_SMPTE_C,
                                          kCVAttachmentMode_ShouldPropagate);
                    CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey,
                                          kCVImageBufferTransferFunction_ITU_R_709_2,
                                          kCVAttachmentMode_ShouldPropagate);
                    if (s->emittedCount < 5) {
                        IOSurfaceRef ios = CVPixelBufferGetIOSurface(pb);
                        FILE *lf = fopen("/tmp/venus_vt_emit.log", "a");
                        if (lf) {
                            fprintf(lf, "[%d %s] emit #%u %ux%u pb=%zux%zu fromPool=%d iosurf=%u y0=%u uv0=%u\n",
                                    (int)getpid(), getprogname() ?: "?", s->emittedCount, w, h, pbW, pbH,
                                    fromPool ? 1 : 0, ios ? (unsigned)IOSurfaceGetID(ios) : 0u,
                                    (unsigned)y0, (unsigned)uv0);
                            fclose(lf);
                        }
                    }
                }
            } else {
                CVPixelBufferRelease(pb);
                pb = nullptr;
            }
        }
        if (dbg && (!pb || s->emittedCount == 0)) {
            fprintf(stderr, "VENUS_VT emitSlotFrame pb=%p poolRet=%d createRet=%d lockRet=%d copyOk=%d "
                    "w=%u h=%u avail=%zu src(%u,%u,%u) pb(%zu,%zu) dst(%p,%p,%zu,%zu) iosurf=%p\n",
                    (void *)pb, (int)poolRet, (int)createRet, (int)lockRet, (int)copyOk,
                    w, h, avail, dr.yStride, dr.uvOffset, dr.uvStride,
                    pbW, pbH, (void *)dstY, (void *)dstUV, dstYStride, dstUvStride,
                    pb ? (void *)CVPixelBufferGetIOSurface(pb) : nullptr);
        }
        if (pb) ++s->emittedCount;
    }

    if (getenv("PICASSO_VENUS_ZC") != nullptr &&
        dr.yStride == s->openInfo.yStride && dr.uvOffset == s->openInfo.uvOffset &&
        tryBindFreshSurfaceSlotLocked(s, dr.slotIndex, w, h, dr.yStride, dr.uvOffset, dr.uvStride)) {
        // Bound slot already queued by kPicassoVenusSessionBindSlot.
    } else {
        PicassoVenusReleaseReq rrq = { dr.slotIndex, 0 };
        IOConnectCallStructMethod(s->conn, kPicassoVenusSessionReleaseSlot, &rrq, sizeof(rrq), nullptr, nullptr);
    }

    VTDecodeInfoFlags outFlags = pb ? 0u : kVTDecodeInfo_FrameDropped;
    if (infoFlagsOut) *infoFlagsOut = outFlags;
    gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, pb ? noErr : kVTAllocationFailedErr, outFlags, pb);
    if (pb) CVPixelBufferRelease(pb);
    return true;
}

static OSStatus venusDecodeFrame(CMBaseObjectRef dec, void *frameRefCon, CMSampleBufferRef sampleBuffer,
                                 VTDecodeFrameFlags decodeFlags, VTDecodeInfoFlags *infoFlagsOut) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(dec));
    if (!s || !s->lock) return kVTInvalidSessionErr;

    std::lock_guard<std::mutex> guard(*s->lock);
    if (s->invalidated || !s->initialized || !s->conn || !s->inMapAddr || !s->outMapAddr) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        if (s->session) {
            gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTInvalidSessionErr, kVTDecodeInfo_FrameDropped, nullptr);
        }
        return kVTInvalidSessionErr;
    }

    // Drain mode when sampleBuffer == nullptr
    if (!sampleBuffer) {
        PicassoVenusDecodeReq drq = {};
        drq.flags = kPicassoVenusFlagEos;
        drq.timeoutMs = 500u;
        PicassoVenusDecodeResp drsp = {};
        size_t drspSz = sizeof(drsp);
        IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &drq, sizeof(drq), &drsp, &drspSz);
        while (drsp.hasFrame && drsp.filledLen && !(drsp.flags & kPicassoVenusFlagEos)) {
            void *emitRef = popPendingRefLocked(s, drsp.ptsUs, frameRefCon);
            emitSlotFrame(s, emitRef, drsp, decodeFlags, infoFlagsOut);
            drq = {}; drq.timeoutMs = 100u;
            drsp = {}; drspSz = sizeof(drsp);
            if (IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &drq, sizeof(drq), &drsp, &drspSz) != KERN_SUCCESS)
                break;
        }
        return noErr;
    }

    CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sampleBuffer);
    if (!bb) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTVideoDecoderBadDataErr, kVTDecodeInfo_FrameDropped, nullptr);
        return kVTVideoDecoderBadDataErr;
    }
    size_t dataLen = CMBlockBufferGetDataLength(bb);
    if (!dataLen || dataLen > s->inMapSize) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTVideoDecoderBadDataErr, kVTDecodeInfo_FrameDropped, nullptr);
        return kVTVideoDecoderBadDataErr;
    }
    s->scratchRaw->resize(dataLen);
    if (CMBlockBufferCopyDataBytes(bb, 0, dataLen, s->scratchRaw->data()) != kCMBlockBufferNoErr) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTVideoDecoderBadDataErr, kVTDecodeInfo_FrameDropped, nullptr);
        return kVTVideoDecoderBadDataErr;
    }

    // Check if format changed on this sample buffer.
    CMFormatDescriptionRef sbFmt = CMSampleBufferGetFormatDescription(sampleBuffer);
    if (sbFmt && s->formatDesc && !CFEqual(sbFmt, s->formatDesc)) {
        (void)extractConfigFromFormatDesc(sbFmt, s->isHevc, *s->configAnnexB, s->nalLenSize);
        CFRelease(s->formatDesc);
        s->formatDesc = static_cast<CMFormatDescriptionRef>(CFRetain(sbFmt));
        s->sentConfig = false;
    }

    // Peek sync flag to decide whether to prepend parameter sets on keyframes.
    bool isSync = false;
    bool needPrefix = !s->sentConfig && s->configAnnexB && !s->configAnnexB->empty();
    if (!venus_convert_length_prefixed_au(s->scratchRaw->data(), s->scratchRaw->size(), s->nalLenSize,
                                          needPrefix ? s->configAnnexB : nullptr,
                                          *s->scratchAnnexB, s->isHevc, &isSync)) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTVideoDecoderBadDataErr, kVTDecodeInfo_FrameDropped, nullptr);
        return kVTVideoDecoderBadDataErr;
    }
    if (isSync && s->sentConfig && s->configAnnexB && !s->configAnnexB->empty()) {
        // Also ensure parameter sets precede subsequent IDR frames for resilience.
        venus_convert_length_prefixed_au(s->scratchRaw->data(), s->scratchRaw->size(), s->nalLenSize,
                                         s->configAnnexB, *s->scratchAnnexB, s->isHevc, &isSync);
    }

    if (s->scratchAnnexB->size() > s->inMapSize) {
        if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
        gApi.VTDecoderSessionEmitDecodedFrame(s->session, frameRefCon, kVTAllocationFailedErr, kVTDecodeInfo_FrameDropped, nullptr);
        return kVTAllocationFailedErr;
    }

    uint8_t *inPtr = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(s->inMapAddr));
    memcpy(inPtr, s->scratchAnnexB->data(), s->scratchAnnexB->size());

    uint64_t tag = static_cast<uint64_t>(++s->frameCounter);
    if (s->pendingRefCons) s->pendingRefCons->push_back({ tag, frameRefCon });

    PicassoVenusDecodeReq drq = {};
    drq.inputOffset = 0u;
    drq.inputLength = static_cast<uint32_t>(s->scratchAnnexB->size());
    drq.flags = (needPrefix ? kPicassoVenusFlagCodecConfig : 0u) |
                (isSync ? kPicassoVenusFlagSyncFrame : 0u) |
                kPicassoVenusFlagNoWait;
    drq.timeoutMs = 120u;
    drq.ptsUs = tag;
    s->sentConfig = true;

    PicassoVenusDecodeResp drsp = {};
    size_t drspSz = sizeof(drsp);
    kern_return_t kr = IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &drq, sizeof(drq), &drsp, &drspSz);
    if (kr != KERN_SUCCESS || drsp.status < 0) {
        if (s->pendingRefCons && !s->pendingRefCons->empty()) {
            void *dropRef = popPendingRefLocked(s, tag, frameRefCon);
            if (infoFlagsOut) *infoFlagsOut = kVTDecodeInfo_FrameDropped;
            gApi.VTDecoderSessionEmitDecodedFrame(s->session, dropRef, kVTVideoDecoderMalfunctionErr, kVTDecodeInfo_FrameDropped, nullptr);
        }
        return kVTVideoDecoderMalfunctionErr;
    }

    // Emit any ready frame(s) pairing with queued frameRefCons in display order.
    if (infoFlagsOut) *infoFlagsOut = 0;
    bool curFrameEmitted = false;
    while (drsp.hasFrame && drsp.filledLen && !(drsp.flags & kPicassoVenusFlagEos)) {
        void *emitRef = popPendingRefLocked(s, drsp.ptsUs, frameRefCon);
        if (emitRef == frameRefCon) curFrameEmitted = true;
        emitSlotFrame(s, emitRef, drsp, decodeFlags, (emitRef == frameRefCon) ? infoFlagsOut : nullptr);
        PicassoVenusDecodeReq pollReq = {};
        drsp = {};
        drspSz = sizeof(drsp);
        if (IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &pollReq, sizeof(pollReq), &drsp, &drspSz) != KERN_SUCCESS)
            break;
    }
    if (!curFrameEmitted && infoFlagsOut) {
        *infoFlagsOut = kVTDecodeInfo_Asynchronous;
    }
    return noErr;
}

static Boolean venusCanAcceptFormatDesc(CMBaseObjectRef dec, CMFormatDescriptionRef formatDesc) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(dec));
    if (!s || !formatDesc) return false;
    if (CMFormatDescriptionGetMediaType(formatDesc) != kCMMediaType_Video) return false;
    FourCharCode sub = CMFormatDescriptionGetMediaSubType(formatDesc);
    if (s->isHevc) {
        if (sub != kCMVideoCodecType_HEVC) return false;
    } else {
        if (sub != kCMVideoCodecType_H264) return false;
    }
    CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(formatDesc);
    if (dims.width <= 0 || dims.height <= 0 || dims.width > 4096 || dims.height > 2176) return false;
    if (s->width && s->height &&
        (static_cast<uint32_t>(dims.width) != s->width || static_cast<uint32_t>(dims.height) != s->height)) {
        return false;
    }
    return true;
}

static OSStatus venusFinishDelayedFrames(CMBaseObjectRef dec) {
    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(dec));
    if (!s || !s->lock) return kVTInvalidSessionErr;

    std::lock_guard<std::mutex> guard(*s->lock);
    if (s->invalidated || !s->initialized || !s->conn || !s->outMapAddr) {
        if (s->session && s->pendingRefCons) {
            while (!s->pendingRefCons->empty()) {
                void *dropRef = s->pendingRefCons->front().refCon;
                s->pendingRefCons->pop_front();
                gApi.VTDecoderSessionEmitDecodedFrame(s->session, dropRef, noErr, kVTDecodeInfo_FrameDropped, nullptr);
            }
        }
        return noErr;
    }
    if (!s->pendingRefCons || s->pendingRefCons->empty()) {
        return noErr;
    }

    PicassoVenusDecodeReq drq = {};
    drq.flags = kPicassoVenusFlagEos;
    drq.timeoutMs = 500u;
    PicassoVenusDecodeResp drsp = {};
    size_t drspSz = sizeof(drsp);
    if (IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &drq, sizeof(drq), &drsp, &drspSz) == KERN_SUCCESS) {
        while (drsp.hasFrame && drsp.filledLen && !(drsp.flags & kPicassoVenusFlagEos)) {
            if (s->pendingRefCons->empty()) break;
            void *emitRef = popPendingRefLocked(s, drsp.ptsUs, nullptr);
            emitSlotFrame(s, emitRef, drsp, 0u, nullptr);
            drq = {};
            drq.timeoutMs = 150u;
            drsp = {};
            drspSz = sizeof(drsp);
            if (IOConnectCallStructMethod(s->conn, kPicassoVenusSessionDecode, &drq, sizeof(drq), &drsp, &drspSz) != KERN_SUCCESS)
                break;
        }
    }
    while (!s->pendingRefCons->empty()) {
        void *dropRef = s->pendingRefCons->front().refCon;
        s->pendingRefCons->pop_front();
        if (s->session) {
            gApi.VTDecoderSessionEmitDecodedFrame(s->session, dropRef, noErr, kVTDecodeInfo_FrameDropped, nullptr);
        }
    }
    return noErr;
}

static const CMBaseClassV1 kVenusBaseClass = {
    1,
    sizeof(VenusDecoderStorage),
    nullptr, // equal
    venusInvalidate,
    venusFinalize,
    venusCopyDebugDesc,
    venusCopyProperty,
    venusSetProperty,
    nullptr, // notificationBarrier
    nullptr, // protocols
    nullptr, // reserved
};

static const VTVideoDecoderVTableV3 kVenusDecoderVTable = {
    3,
    venusStartSession,
    venusDecodeFrame,
    venusCopySupportedPropDict,
    nullptr, // setProperties
    nullptr, // copySerializableProperties
    venusCanAcceptFormatDesc,
    venusFinishDelayedFrames,
    nullptr, // startTileSession
    nullptr, // decodeTile
};

static const CMBaseVTableSpec kVenusVTableSpec = {
    0,
    &kVenusBaseClass,
    &kVenusDecoderVTable,
};

static OSStatus PicassoVenusVT_CreateInstance(CMVideoCodecType codecType, CFAllocatorRef allocator,
                                              CMBaseObjectRef *videoDecoderOut) {
    const bool dbg = getenv("VENUS_VT_DEBUG") != nullptr;
    initApi();
    if (dbg) fprintf(stderr, "VENUS_VT CreateInstance codec=%x gApi.ok=%d\n", (unsigned)codecType, gApi.ok);
    if (!gApi.ok || !videoDecoderOut) return kVTVideoDecoderNotAvailableNowErr;
    if (codecType != kCMVideoCodecType_H264 && codecType != kCMVideoCodecType_HEVC) {
        return kVTVideoDecoderUnsupportedDataFormatErr;
    }
    *videoDecoderOut = nullptr;
    CMBaseObjectRef obj = nullptr;
    OSStatus err = gApi.CMDerivedObjectCreate(allocator ? allocator : kCFAllocatorDefault,
                                              &kVenusVTableSpec, gApi.VTVideoDecoderGetClassID(), &obj);
    if (err != noErr || !obj) {
        if (dbg) fprintf(stderr, "VENUS_VT CMDerivedObjectCreate failed err=%d obj=%p\n", (int)err, obj);
        return err ? err : kVTAllocationFailedErr;
    }

    auto *s = static_cast<VenusDecoderStorage *>(gApi.CMBaseObjectGetDerivedStorage(obj));
    if (!s) {
        CFRelease(obj);
        return kVTAllocationFailedErr;
    }
    memset(s, 0, sizeof(*s));
    s->codecType = codecType;
    s->isHevc = (codecType == kCMVideoCodecType_HEVC);
    s->nalLenSize = 4u;
    s->configAnnexB = new std::vector<uint8_t>();
    s->scratchAnnexB = new std::vector<uint8_t>();
    s->scratchRaw = new std::vector<uint8_t>();
    s->pendingRefCons = new std::deque<PendingRef>();
    s->lock = new std::mutex();

    *videoDecoderOut = obj;
    return noErr;
}

static bool probeKernelVenusReady(uint32_t *codecsOut) {
    io_service_t svc = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("PicassoVenus"));
    if (!svc) return false;
    io_connect_t conn = 0;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !conn) return false;
    PicassoVenusStatus st = {};
    size_t stSz = sizeof(st);
    kr = IOConnectCallStructMethod(conn, kPicassoVenusGetStatus, nullptr, 0, &st, &stSz);
    IOServiceClose(conn);
    if (kr != KERN_SUCCESS || !st.ready) return false;
    if (codecsOut) *codecsOut = st.codecsMask;
    return true;
}

static NSDictionary *makeDecoderInfo(CMVideoCodecType codec, int maxW, int maxH) {
    (void)maxW;
    (void)maxH;
    NSString *implId = (codec == kCMVideoCodecType_HEVC)
        ? @"org.iosonpixel.picasso.venus.hevc"
        : @"org.iosonpixel.picasso.venus.h264";
    return @{ @"CMClassImplementationID": implId };
}

} // namespace

extern "C" void picasso_venus_vt_register(void) {
    static dispatch_once_t regOnce;
    dispatch_once(&regOnce, ^{
        const char *prog = getprogname();
        if (prog && !strcmp(prog, "configd")) return;

        initApi();
        if (!gApi.ok) return;

        uint32_t codecs = 0;
        if (!probeKernelVenusReady(&codecs)) return;

        OSStatus regH264 = kVTVideoDecoderNotAvailableNowErr;
        OSStatus regHevc = kVTVideoDecoderNotAvailableNowErr;
        if (gApi.VTRegisterVideoDecoderWithInfo) {
            NSDictionary *h264Info = makeDecoderInfo(kCMVideoCodecType_H264, 4096, 2176);
            NSDictionary *hevcInfo = makeDecoderInfo(kCMVideoCodecType_HEVC, 4096, 2176);
            regH264 = gApi.VTRegisterVideoDecoderWithInfo(kCMVideoCodecType_H264,
                                                           (__bridge CFDictionaryRef)h264Info,
                                                           PicassoVenusVT_CreateInstance);
            regHevc = gApi.VTRegisterVideoDecoderWithInfo(kCMVideoCodecType_HEVC,
                                                           (__bridge CFDictionaryRef)hevcInfo,
                                                           PicassoVenusVT_CreateInstance);
        }
        if (gApi.VTRegisterVideoDecoder) {
            if (!gApi.VTRegisterVideoDecoderWithInfo || regH264 != noErr) {
                gApi.VTRegisterVideoDecoder(kCMVideoCodecType_H264, PicassoVenusVT_CreateInstance);
            }
            if (!gApi.VTRegisterVideoDecoderWithInfo || regHevc != noErr) {
                gApi.VTRegisterVideoDecoder(kCMVideoCodecType_HEVC, PicassoVenusVT_CreateInstance);
            }
        }
    });
}

extern "C" __attribute__((visibility("default")))
void ExampleIPBDecoderRegister(void) {
    picasso_venus_vt_register();
}

__attribute__((constructor))
static void picasso_venus_vt_ctor(void) {
    picasso_venus_vt_register();
}
