// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure header-only Qualcomm SM7250 Iris1 (Venus v4) HFI packetization, lock-free
// interface queue ring, NV12 layout math, and ELF32 firmware load planning.
#ifndef PICASSO_VENUS_HFI_H
#define PICASSO_VENUS_HFI_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Memory & hardware constants from picasso lito.dtsi & videocc-lito.c ----
enum {
    kVenusCarveoutBase = 0x86a00000u,
    kVenusCarveoutSize = 0x00500000u,
    kVenusMdtBase      = 0x8bc18000u,
    kVenusMdtMaxSize   = 0x00003000u,
    kVenusMmioBase     = 0x0aa00000u,
    kVenusMmioSize     = 0x00100000u,
    kVenusSpiNumber    = 0xaeu,        // GIC_SPI 0xae => INTID 206
    kVenusGicIntId     = 32u + 0xaeu,
    kVenusPasId        = 9u,
    kVenusSharedQSize  = 0x00300000u,  // 3 MiB
    kVenusSfrOffset    = 0x002fe000u,  // SFR page at +0x2fe000 inside UC region
    kVenusSfrSize      = 0x00001000u,  // 4 KiB
    kVenusQueueBytes   = 0x000c8000u,  // 800 KiB per queue (1024 * 50 * 16)
    kVenusQueueWords   = kVenusQueueBytes / 4u,
};

// ---- Iris1 Wrapper / CPU CS / CPU IC register offsets (hfi_io_common.h + hfi_iris1.c) ----
enum {
    kVenusCpuCsA2hSoftIntClr   = 0xd201cu,
    kVenusCpuCsHfiDspQtblAddr  = 0xd2034u,
    kVenusCpuCsHfiDspUcAddr    = 0xd2038u,
    kVenusCpuCsHfiDspUcSize    = 0xd203cu,
    kVenusCpuCsCtrlInit        = 0xd2048u,
    kVenusCpuCsCtrlStatus      = 0xd204cu,
    kVenusCpuCsQtblInfo        = 0xd2050u,
    kVenusCpuCsQtblAddr        = 0xd2054u,
    kVenusCpuCsVersionInfo     = 0xd2058u,
    kVenusCpuCsSfrAddr         = 0xd205cu,
    kVenusCpuCsMmapAddr        = 0xd2060u,
    kVenusCpuCsUcRegionAddr    = 0xd2064u,
    kVenusCpuCsUcRegionSize    = 0xd2068u,

    kVenusCpuIcSoftInt         = 0xdf018u,
    kVenusCpuIcSoftIntH2aMask  = (1u << 15),

    kVenusWrapperHwVersion     = 0xe0000u,
    kVenusWrapperIntrStatus    = 0xe000cu,
    kVenusWrapperIntrMask      = 0xe0010u,
    kVenusWrapperIntrClear     = 0xe0014u,
    kVenusWrapperIntrA2hCpu    = (1u << 2),
    kVenusWrapperIntrA2hWd     = (1u << 4),

    kVenusWrapperCpuClkConfig  = 0xe2000u,
    kVenusWrapperCpuCgcDis     = 0xe2010u,
    kVenusWrapperCpuStatus     = 0xe2014u,
};

// ---- HFI v4 Constants (techpack/video/msm/vidc/vidc_hfi_helper.h + vidc_hfi.h) ----
enum {
    HFI_DOMAIN_BASE_COMMON = 0x00000000u,
    HFI_DOMAIN_BASE_VDEC   = 0x01000000u,
    HFI_DOMAIN_BASE_VENC   = 0x02000000u,
    HFI_ARCH_COMMON_OFFSET = 0x00000000u,
    HFI_ARCH_OX_OFFSET     = 0x00200000u,
    HFI_OX_BASE            = 0x01000000u,

    HFI_VIDEO_ARCH_OX        = 1u,
    HFI_VIDEO_DOMAIN_ENCODER = 1u,
    HFI_VIDEO_DOMAIN_DECODER = 2u,

    HFI_VIDEO_CODEC_H264 = 0x00000002u,
    HFI_VIDEO_CODEC_VP8  = 0x00001000u,
    HFI_VIDEO_CODEC_HEVC = 0x00002000u,
    HFI_VIDEO_CODEC_VP9  = 0x00004000u,

    HFI_CMD_SYS_INIT             = 0x00010001u,
    HFI_CMD_SYS_PC_PREP          = 0x00010002u,
    HFI_CMD_SYS_SET_PROPERTY     = 0x00010005u,
    HFI_CMD_SYS_GET_PROPERTY     = 0x00010006u,
    HFI_CMD_SYS_SESSION_INIT     = 0x00010007u,
    HFI_CMD_SYS_SESSION_END      = 0x00010008u,
    HFI_CMD_SYS_PING             = 0x00210002u,

    HFI_CMD_SESSION_SET_PROPERTY      = 0x00011001u,
    HFI_CMD_SESSION_SET_BUFFERS       = 0x00011002u,
    HFI_CMD_SESSION_LOAD_RESOURCES    = 0x00211001u,
    HFI_CMD_SESSION_START             = 0x00211002u,
    HFI_CMD_SESSION_STOP              = 0x00211003u,
    HFI_CMD_SESSION_EMPTY_BUFFER      = 0x00211004u,
    HFI_CMD_SESSION_FILL_BUFFER       = 0x00211005u,
    HFI_CMD_SESSION_FLUSH             = 0x00211008u,
    HFI_CMD_SESSION_GET_PROPERTY      = 0x00211009u,
    HFI_CMD_SESSION_RELEASE_BUFFERS   = 0x0021100Bu,
    HFI_CMD_SESSION_RELEASE_RESOURCES = 0x0021100Cu,
    HFI_CMD_SESSION_CONTINUE          = 0x0021100Du,

    HFI_MSG_SYS_INIT_DONE        = 0x00020001u,
    HFI_MSG_SYS_PC_PREP_DONE     = 0x00020002u,
    HFI_MSG_SYS_DEBUG            = 0x00020004u,
    HFI_MSG_SYS_SESSION_INIT_DONE= 0x00020006u,
    HFI_MSG_SYS_SESSION_END_DONE = 0x00020007u,
    HFI_MSG_SYS_PROPERTY_INFO    = 0x0002000Au,

    HFI_MSG_EVENT_NOTIFY                 = 0x00021001u,
    HFI_MSG_SESSION_LOAD_RESOURCES_DONE  = 0x00221001u,
    HFI_MSG_SESSION_START_DONE           = 0x00221002u,
    HFI_MSG_SESSION_STOP_DONE            = 0x00221003u,
    HFI_MSG_SESSION_FLUSH_DONE           = 0x00221006u,
    HFI_MSG_SESSION_EMPTY_BUFFER_DONE    = 0x00221007u,
    HFI_MSG_SESSION_FILL_BUFFER_DONE     = 0x00221008u,
    HFI_MSG_SESSION_PROPERTY_INFO        = 0x00221009u,
    HFI_MSG_SESSION_RELEASE_RESOURCES_DONE = 0x0022100Au,
    HFI_MSG_SESSION_RELEASE_BUFFERS_DONE   = 0x0022100Cu,

    HFI_DEBUG_MODE_QUEUE                    = 0x00000001u,
    HFI_PROPERTY_SYS_DEBUG_CONFIG           = 0x00000001u,
    HFI_PROPERTY_SYS_CODEC_POWER_PLANE_CTRL = 0x00000005u,
    HFI_PROPERTY_SYS_IMAGE_VERSION          = 0x00000006u,

    HFI_PROPERTY_PARAM_FRAME_SIZE                   = 0x00001001u,
    HFI_PROPERTY_PARAM_UNCOMPRESSED_PLANE_ACTUAL_INFO = 0x00001002u,
    HFI_PROPERTY_PARAM_UNCOMPRESSED_FORMAT_SELECT   = 0x00001003u,
    HFI_PROPERTY_PARAM_PROFILE_LEVEL_CURRENT        = 0x00001005u,
    HFI_PROPERTY_PARAM_CODEC_SUPPORTED              = 0x00001009u,
    HFI_PROPERTY_PARAM_NAL_STREAM_FORMAT_SELECT     = 0x0000100Bu,
    HFI_PROPERTY_PARAM_WORK_MODE                    = 0x00001015u,
    HFI_PROPERTY_PARAM_WORK_ROUTE                   = 0x00001017u,
    HFI_PROPERTY_CONFIG_VIDEOCORES_USAGE            = 0x00002002u,

    HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL          = 0x00201001u,
    HFI_PROPERTY_PARAM_UNCOMPRESSED_PLANE_ACTUAL_CONSTRAINTS_INFO = 0x00201002u,
    HFI_PROPERTY_PARAM_BUFFER_ALLOC_MODE            = 0x00201008u,
    HFI_PROPERTY_PARAM_BUFFER_SIZE_MINIMUM          = 0x0020100Cu,
    HFI_PROPERTY_CONFIG_BUFFER_REQUIREMENTS         = 0x00202001u,

    HFI_PROPERTY_PARAM_VDEC_MULTI_STREAM            = 0x01003001u,
    HFI_PROPERTY_PARAM_VDEC_CONCEAL_COLOR           = 0x01003002u,
    HFI_PROPERTY_PARAM_VDEC_PIXEL_BITDEPTH          = 0x01003007u,
    HFI_PROPERTY_PARAM_VDEC_PIC_STRUCT              = 0x01003009u,
    HFI_PROPERTY_PARAM_VDEC_COLOUR_SPACE            = 0x0100300Au,
    HFI_PROPERTY_PARAM_VDEC_DPB_COUNTS_LITO         = 0x0100300Bu,
    HFI_PROPERTY_PARAM_VDEC_OUTPUT_ORDER            = 0x01203005u,
    HFI_PROPERTY_PARAM_VDEC_DPB_COUNTS              = 0x0120300Eu,
    HFI_PROPERTY_CONFIG_VDEC_ENTROPY                = 0x01204004u,
    HFI_INDEX_EXTRADATA_INPUT_CROP                  = 0x0700000Eu,

    HFI_BUFFER_INPUT             = 0x1u,
    HFI_BUFFER_OUTPUT            = 0x2u,
    HFI_BUFFER_OUTPUT2           = 0x3u,
    HFI_BUFFER_INTERNAL_PERSIST  = 0x4u,
    HFI_BUFFER_INTERNAL_PERSIST1 = 0x5u,
    HFI_BUFFER_INTERNAL_SCRATCH  = 0x6u,
    HFI_BUFFER_INTERNAL_SCRATCH1 = 0x7u,
    HFI_BUFFER_INTERNAL_SCRATCH2 = 0x8u,
    HFI_BUFFER_EXTRADATA_OUTPUT  = 0xAu,
    HFI_BUFFER_EXTRADATA_OUTPUT2 = 0xBu,
    HFI_BUFFER_EXTRADATA_INPUT   = 0xCu,

    HFI_COLOR_FORMAT_NV12        = 0x0002u,
    HFI_COLOR_FORMAT_NV21        = 0x0003u,
    HFI_COLOR_FORMAT_NV12_UBWC   = 0x8002u,

    HFI_WORKMODE_1 = 0x1u,
    HFI_WORKMODE_2 = 0x2u,
    HFI_BUFFER_MODE_DYNAMIC = HFI_OX_BASE + 0x3u,
    HFI_OUTPUT_ORDER_DISPLAY = HFI_OX_BASE + 0x1u,
    HFI_FLUSH_OUTPUT = HFI_OX_BASE + 0x2u,
    HFI_FLUSH_ALL = HFI_OX_BASE + 0x4u,
    HFI_NAL_FORMAT_STARTCODES = 0x1u,

    HFI_EVENT_SYS_ERROR                  = 0x1u,
    HFI_EVENT_SESSION_ERROR              = 0x2u,
    HFI_EVENT_SESSION_SEQUENCE_CHANGED   = HFI_OX_BASE + 0x3u,
    HFI_EVENT_SESSION_PROPERTY_CHANGED   = HFI_OX_BASE + 0x4u,
    HFI_EVENT_RELEASE_BUFFER_REFERENCE   = HFI_OX_BASE + 0x6u,

    HFI_EVENT_DATA_SEQUENCE_CHANGED_SUFFICIENT   = HFI_OX_BASE + 0x1u,
    HFI_EVENT_DATA_SEQUENCE_CHANGED_INSUFFICIENT = HFI_OX_BASE + 0x2u,

    HFI_BUFFERFLAG_EOS              = 0x00000001u,
    HFI_BUFFERFLAG_STARTTIME        = 0x00000002u,
    HFI_BUFFERFLAG_DECODEONLY       = 0x00000004u,
    HFI_BUFFERFLAG_DATACORRUPT      = 0x00000008u,
    HFI_BUFFERFLAG_ENDOFFRAME       = 0x00000010u,
    HFI_BUFFERFLAG_SYNCFRAME        = 0x00000020u,
    HFI_BUFFERFLAG_CODECCONFIG      = 0x00000080u,
    HFI_BUFFERFLAG_TIMESTAMPINVALID = 0x00000100u,
    HFI_BUFFERFLAG_READONLY         = 0x00000200u,

    HFI_IFACEQ_DFLT_QHDR = 0x01010000u,
    HFI_Q_ID_CMD         = 0x00u,
    HFI_Q_ID_MSG         = 0x01u,
    HFI_Q_ID_DBG         = 0x02u,
};

// ---- Shared HFI queue structs (exact match to 64-bit techpack hfi_common.h / redfin venus_core.c) ----
struct HfiQueueTableHeader {
    uint32_t qtbl_version;
    uint32_t qtbl_size;
    uint32_t qtbl_qhdr0_offset;
    uint32_t qtbl_qhdr_size;
    uint32_t qtbl_num_q;
    uint32_t qtbl_num_active_q;
    uint64_t device_addr;
    char     name[256];
};

struct HfiQueueHeader {
    uint32_t qhdr_status;
    uint32_t qhdr_start_addr;
    uint32_t qhdr_type;
    uint32_t qhdr_q_size;
    uint32_t qhdr_pkt_size;
    uint32_t qhdr_pkt_drop_cnt;
    uint32_t qhdr_rx_wm;
    uint32_t qhdr_tx_wm;
    uint32_t qhdr_rx_req;
    uint32_t qhdr_tx_req;
    uint32_t qhdr_rx_irq_status;
    uint32_t qhdr_tx_irq_status;
    uint32_t qhdr_read_idx;
    uint32_t qhdr_write_idx;
};

struct HfiBufferRequirements {
    uint32_t buffer_type;
    uint32_t buffer_size;
    uint32_t buffer_region_size;
    uint32_t buffer_count_min;
    uint32_t buffer_count_min_host;
    uint32_t buffer_count_actual;
    uint32_t contiguous;
    uint32_t buffer_alignment;
};

struct HfiBufferInfo {
    uint32_t buffer_addr;
    uint32_t extra_data_addr;
};

struct HfiCmdSysInitPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t arch_type;
};

struct HfiCmdSysGetPropertyPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t num_properties;
    uint32_t prop_id;
};

struct HfiCmdSysSessionInitPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t session_domain;
    uint32_t session_codec;
};

struct HfiCmdSessionHdrPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
};

struct HfiCmdSessionEtbCompressedPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t time_stamp_hi;
    uint32_t time_stamp_lo;
    uint32_t flags;
    uint32_t mark_target;
    uint32_t mark_data;
    uint32_t offset;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t input_tag;
    uint32_t packet_buffer;
    uint32_t extra_data_buffer;
    uint32_t rgData[1];
};

struct HfiCmdSessionFtbPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t stream_id;
    uint32_t offset;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t output_tag;
    uint32_t packet_buffer;
    uint32_t extra_data_buffer;
    uint32_t rgData[1];
};

struct HfiCmdSessionFlushPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t flush_type;
};

struct HfiMsgEventNotifyPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t event_id;
    uint32_t event_data1;
    uint32_t event_data2;
    uint32_t rg_ext_event_data[1];
};

struct HfiMsgFbdUncompressedPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t stream_id;
    uint32_t view_id;
    uint32_t error_type;
    uint32_t time_stamp_hi;
    uint32_t time_stamp_lo;
    uint32_t flags;
    uint32_t mark_target;
    uint32_t mark_data;
    uint32_t stats;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t offset;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t start_x_coord;
    uint32_t start_y_coord;
    uint32_t input_tag;
    uint32_t input_tag2;
    uint32_t output_tag;
    uint32_t picture_type;
    uint32_t packet_buffer;
    uint32_t extra_data_buffer;
};

struct HfiMsgEbdPacket {
    uint32_t size;
    uint32_t packet_type;
    uint32_t sid;
    uint32_t error_type;
    uint32_t offset;
    uint32_t filled_len;
    uint32_t input_tag;
    uint32_t packet_buffer;
    uint32_t extra_data_buffer;
    uint32_t flags;
};

// ---- SM7250 Linear NV12 & UBWC buffer sizing (msm_media_info.h) ----
static inline uint32_t venus_align_up(uint32_t v, uint32_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

struct VenusNv12Layout {
    uint32_t width;
    uint32_t height;
    uint32_t yStride;
    uint32_t uvStride;
    uint32_t yScanlines;
    uint32_t uvScanlines;
    uint32_t uvOffset;
    uint32_t totalBytes;
};

static inline struct VenusNv12Layout venus_nv12_linear_layout(uint32_t w, uint32_t h) {
    struct VenusNv12Layout l = {0, 0, 0, 0, 0, 0, 0, 0};
    if (!w || !h) return l;
    l.width = w;
    l.height = h;
    l.yStride = venus_align_up(w, 128u);
    l.uvStride = l.yStride;
    l.yScanlines = venus_align_up(h, 32u);
    l.uvScanlines = l.yScanlines >> 1u;
    l.uvOffset = l.yStride * l.yScanlines;
    l.totalBytes = venus_align_up(l.uvOffset + l.uvStride * l.uvScanlines, 4096u);
    return l;
}

static inline uint32_t venus_nv12_ubwc_size(uint32_t w, uint32_t h) {
    if (!w || !h) return 0;
    uint32_t yStride = venus_align_up(w, 128u);
    uint32_t yScan = venus_align_up(h, 32u);
    uint32_t yPlane = venus_align_up(yStride * yScan, 4096u);
    uint32_t yMetaStride = venus_align_up((w + 31u) / 32u, 64u);
    uint32_t yMetaScan = venus_align_up((h + 7u) / 8u, 16u);
    uint32_t yMeta = venus_align_up(yMetaStride * yMetaScan, 4096u);
    uint32_t uvStride = venus_align_up(w, 128u);
    uint32_t uvScan = venus_align_up((h + 1u) >> 1u, 32u);
    uint32_t uvPlane = venus_align_up(uvStride * uvScan, 4096u);
    uint32_t uvMetaStride = venus_align_up(((w + 1u) / 2u + 15u) / 16u, 64u);
    uint32_t uvMetaScan = venus_align_up((((h + 1u) >> 1u) + 7u) / 8u, 16u);
    uint32_t uvMeta = venus_align_up(uvMetaStride * uvMetaScan, 4096u);
    return venus_align_up(yMeta + yPlane + uvMeta + uvPlane, 4096u);
}

// ---- Interface Queue Table Initialization & Ring Access ----
static inline void venus_hfi_init_queues(void *baseVa, uint32_t baseIova) {
    volatile uint32_t *words = (volatile uint32_t *)baseVa;
    for (uint32_t i = 0; i < (kVenusSharedQSize >> 2u); ++i) words[i] = 0u;
    const uint32_t tblBytes = (uint32_t)(sizeof(struct HfiQueueTableHeader) + 3u * sizeof(struct HfiQueueHeader));
    uint32_t t[(sizeof(struct HfiQueueTableHeader) + 3u * sizeof(struct HfiQueueHeader)) >> 2u];
    memset(t, 0, sizeof(t));
    t[0] = 0u;                                              // qtbl_version
    t[1] = tblBytes;                                        // qtbl_size (0x1c8)
    t[2] = (uint32_t)sizeof(struct HfiQueueTableHeader);    // qtbl_qhdr0_offset (0x120)
    t[3] = (uint32_t)sizeof(struct HfiQueueHeader);         // qtbl_qhdr_size (0x38)
    t[4] = 3u;                                              // qtbl_num_q
    t[5] = 3u;                                              // qtbl_num_active_q
    // t[6..7] = device_addr: left 0 for firmware (matches SM7250 redfin/venus_core.c)
    memcpy(&t[8], "msm_v4l2_vidc", 14u);

    uint32_t offset = tblBytes;
    for (uint32_t i = 0; i < 3u; ++i) {
        uint32_t *h = &t[(sizeof(struct HfiQueueTableHeader) + i * sizeof(struct HfiQueueHeader)) >> 2u];
        h[0] = 1u;                          // qhdr_status
        h[1] = baseIova + offset;           // qhdr_start_addr
        h[2] = HFI_IFACEQ_DFLT_QHDR | i;    // qhdr_type
        h[3] = kVenusQueueWords;            // qhdr_q_size (words)
        h[6] = 1u;                          // qhdr_rx_wm
        h[7] = 1u;                          // qhdr_tx_wm
        h[8] = (i == 2u) ? 0u : 1u;         // qhdr_rx_req (0 on debug queue)
        offset += kVenusQueueBytes;
    }
    for (uint32_t i = 0; i < (tblBytes >> 2u); ++i) words[i] = t[i];
    words[kVenusSfrOffset >> 2u] = kVenusSfrSize;
}

static inline uint32_t venus_hfi_q_data_offset(uint32_t qIdx) {
    return (uint32_t)(sizeof(struct HfiQueueTableHeader) + 3u * sizeof(struct HfiQueueHeader)) + qIdx * kVenusQueueBytes;
}

// Write one HFI packet (multiple of 4 bytes) to CMDQ (idx 0). Returns 0 on ok, -1 invalid, -2 full.
static inline int venus_hfi_queue_write(void *tableVa, uint32_t qIdx, const void *pkt, int *needsIrqOut) {
    if (!tableVa || !pkt || qIdx >= 3u) return -1;
    const uint32_t pktBytes = *(const uint32_t *)pkt;
    if (!pktBytes || (pktBytes & 3u)) return -1;
    const uint32_t words = pktBytes >> 2u;
    if (words >= kVenusQueueWords) return -1;

    uint8_t *base = (uint8_t *)tableVa;
    volatile struct HfiQueueHeader *qh =
        (volatile struct HfiQueueHeader *)(base + sizeof(struct HfiQueueTableHeader)) + qIdx;
    volatile uint32_t *ring = (volatile uint32_t *)(base + venus_hfi_q_data_offset(qIdx));

    const uint32_t r = qh->qhdr_read_idx;
    const uint32_t w = qh->qhdr_write_idx;
    if (r >= kVenusQueueWords || w >= kVenusQueueWords) return -1;
    const uint32_t empty = (w >= r) ? (kVenusQueueWords - (w - r)) : (r - w);
    if (empty <= words) {
        qh->qhdr_tx_req = 1u;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return -2;
    }
    qh->qhdr_tx_req = 0u;

    const uint32_t *src = (const uint32_t *)pkt;
    uint32_t nw = w;
    for (uint32_t i = 0; i < words; ++i) {
        ring[nw] = src[i];
        if (++nw == kVenusQueueWords) nw = 0u;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    qh->qhdr_write_idx = nw;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (needsIrqOut) *needsIrqOut = (qh->qhdr_rx_req != 0);
    return 0;
}

// Read one HFI packet from MSGQ (idx 1) or DBGQ (idx 2).
// Returns 0 on packet read, 1 if empty, -1 if corrupt/truncated.
static inline int venus_hfi_queue_read(void *tableVa, uint32_t qIdx, void *outPkt, uint32_t maxBytes, int *txReqOut) {
    if (txReqOut) *txReqOut = 0;
    if (!tableVa || !outPkt || maxBytes < 8u || qIdx >= 3u) return -1;

    uint8_t *base = (uint8_t *)tableVa;
    volatile struct HfiQueueHeader *qh =
        (volatile struct HfiQueueHeader *)(base + sizeof(struct HfiQueueTableHeader)) + qIdx;
    volatile uint32_t *ring = (volatile uint32_t *)(base + venus_hfi_q_data_offset(qIdx));

    const uint32_t r = qh->qhdr_read_idx;
    const uint32_t w = qh->qhdr_write_idx;
    if (r >= kVenusQueueWords || w >= kVenusQueueWords) return -1;
    if (r == w) {
        qh->qhdr_rx_req = (qIdx == 2u) ? 0u : 1u;
        return 1;
    }

    const uint32_t pktBytes = ring[r];
    if (pktBytes < 8u || (pktBytes & 3u) || pktBytes > maxBytes) return -1;
    const uint32_t words = pktBytes >> 2u;
    const uint32_t avail = (w >= r) ? (w - r) : (kVenusQueueWords - r + w);
    if (words > avail) return -1;

    uint32_t *dst = (uint32_t *)outPkt;
    uint32_t nr = r;
    for (uint32_t i = 0; i < words; ++i) {
        dst[i] = ring[nr];
        if (++nr == kVenusQueueWords) nr = 0u;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    qh->qhdr_read_idx = nr;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (txReqOut) *txReqOut = (qh->qhdr_tx_req != 0);
    return 0;
}

// ---- ELF32 Split-Firmware Load Planner for venus.mdt / venus.b00..bNN ----
struct VenusLoadSeg {
    uint32_t phdrIndex;
    uint32_t relOffset;
    uint32_t filesz;
    uint32_t memsz;
};

struct VenusLoadPlan {
    uint32_t entry;
    uint32_t minPaddr;
    uint32_t endPaddr;
    uint32_t segCount;
    struct VenusLoadSeg segs[16];
};

static inline uint16_t venus_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8u);
}
static inline uint32_t venus_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static inline int picasso_venus_plan_elf(const uint8_t *mdt, size_t mdtBytes, uint32_t carveoutLimit, struct VenusLoadPlan *plan) {
    if (!mdt || !plan || mdtBytes < 52u) return -22;
    memset(plan, 0, sizeof(*plan));
    if (mdt[0] != 0x7fu || mdt[1] != 'E' || mdt[2] != 'L' || mdt[3] != 'F' || mdt[4] != 1u || mdt[5] != 1u)
        return -8;
    const uint32_t phoff = venus_le32(mdt + 28u);
    const uint16_t phentsize = venus_le16(mdt + 42u);
    const uint16_t phnum = venus_le16(mdt + 44u);
    plan->entry = venus_le32(mdt + 24u);
    if (phentsize < 32u || !phnum || phnum > 32u) return -8;
    if ((size_t)phoff + (size_t)phnum * (size_t)phentsize > mdtBytes) return -8;

    uint32_t minPa = 0xffffffffu, maxPa = 0u;
    uint32_t count = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t *ph = mdt + phoff + (size_t)i * (size_t)phentsize;
        const uint32_t ptype = venus_le32(ph + 0u);
        const uint32_t paddr = venus_le32(ph + 12u);
        const uint32_t filesz = venus_le32(ph + 16u);
        const uint32_t memsz = venus_le32(ph + 20u);
        const uint32_t flags = venus_le32(ph + 24u);
        (void)flags;
        // Skip non-PT_LOAD or QCOM hash segment ((flags >> 24) & 7 == 2).
        if (ptype != 1u || ((flags >> 24u) & 7u) == 2u || !memsz) continue;
        if (filesz > memsz || paddr > UINT32_MAX - memsz) return -8;
        if (count >= 16u) return -28;
        if (paddr < minPa) minPa = paddr;
        if (paddr + memsz > maxPa) maxPa = paddr + memsz;
        plan->segs[count].phdrIndex = i;
        plan->segs[count].relOffset = paddr; // converted to relative below
        plan->segs[count].filesz = filesz;
        plan->segs[count].memsz = memsz;
        ++count;
    }
    if (!count || maxPa <= minPa || (maxPa - minPa) > carveoutLimit) return -28;
    plan->minPaddr = minPa;
    plan->endPaddr = maxPa;
    plan->segCount = count;
    for (uint32_t i = 0; i < count; ++i) plan->segs[i].relOffset -= minPa;
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif
