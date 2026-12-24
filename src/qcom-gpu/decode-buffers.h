/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2020-2022 The Linux Foundation.
 * Copyright (c) 2022-2025 Qualcomm Innovation Center, Inc.
 */
#pragma once
#include "uapi.h"
static inline GPU_U32 IrisDecodeMax(GPU_U32 a,GPU_U32 b){return a>b?a:b;}
static inline GPU_U32 IrisDecodeMin(GPU_U32 a,GPU_U32 b){return a<b?a:b;}
#define IrisDecode_AV1D_SIZE_BSE_COL_MV_64x64 512u
#define IrisDecode_AV1D_SIZE_BSE_COL_MV_128x128 2816u
static inline GPU_U32 IrisDecodeAlign(GPU_U32 n,GPU_U32 a){
return (n+a-1)/a*a;}
static inline GPU_U32 IrisDecodeCeil(GPU_U32 n,GPU_U32 a){
return (n+a-1)/a;}
#define IrisDecode_BIN_BUFFER_THRESHOLD        (1280 * 736)
#define IrisDecode_DMA_ALIGNMENT            256
#define IrisDecode_SIZE_H264D_BUFTAB_T        256
#define IrisDecode_H264D_MAX_SLICE            1800
#define IrisDecode_SIZE_H264D_BSE_CMD_PER_BUF    (32 * 4)
#define IrisDecode_SIZE_H264D_VPP_CMD_PER_BUF    512
#define IrisDecode_VPP_CMD_MAX_SIZE        (1048576u)
#define IrisDecode_NUM_HW_PIC_BUF            32
#define IrisDecode_SIZE_HW_PIC(size_per_buf)    (IrisDecode_NUM_HW_PIC_BUF * (size_per_buf))
#define IrisDecode_SIZE_H264D_HW_PIC_T        (2048u)
#define IrisDecode_LCU_MAX_SIZE_PELS 64
#define IrisDecode_LCU_MIN_SIZE_PELS 16
#define IrisDecode_H265D_MAX_SLICE    1200
#define IrisDecode_SIZE_H265D_BSE_CMD_PER_BUF (16 * sizeof(GPU_U32))
#define IrisDecode_SIZE_H265D_VPP_CMD_PER_BUF (256)
#define IrisDecode_SIZE_H265D_HW_PIC_T IrisDecode_SIZE_H264D_HW_PIC_T
#define IrisDecode_HDR10_HIST_EXTRADATA_SIZE (4 * 1024)
#define IrisDecode_MAX_FE_NBR_DATA_LUMA_LINE_BUFFER_SIZE    640
#define IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE 64
#define IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE    16
#define IrisDecode_MAX_PE_NBR_DATA_LCU64_LINE_BUFFER_SIZE    384
#define IrisDecode_MAX_TILE_COLUMNS        32
#define IrisDecode_MAX_SE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE (128 / 8)
#define IrisDecode_MAX_SE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE (128 / 8)
#define IrisDecode_MAX_FE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE 64
#define IrisDecode_MAX_FE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE 64
#define IrisDecode_BUFFER_ALIGNMENT_32_BYTES 32
#define IrisDecode_AV1D_LCU_MAX_SIZE_PELS 128
#define IrisDecode_BITS_PER_PIX                   16
#define IrisDecode_NUM_LINES_LUMA                 10
#define IrisDecode_NUM_LINES_CHROMA               6
#define IrisDecode_NUM_CTRL_PACK_LCU              10
#define IrisDecode_AV1D_LCU_MIN_SIZE_PELS 64
#define IrisDecode_BITS_PER_CTRL_PACK             128
#define IrisDecode_MAX_PE_NBR_DATA_LCU16_LINE_BUFFER_SIZE 96
#define IrisDecode_MAX_PE_NBR_DATA_LCU32_LINE_BUFFER_SIZE 192
#define IrisDecode_MAX_HEIGHT 2304
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_Y_TILE_WIDTH (32)
#define IrisDecode_AV1D_MAX_TILE_COLS     64
#define IrisDecode_UBWC_TILE_SIZE 256
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_Y_TILE_WIDTH (48)
#define IrisDecode_SIZE_SLIST_BUF_H264        512
#define IrisDecode_NUM_SLIST_BUF_H264        (256 + 32)
#define IrisDecode_H264_DISPLAY_BUF_SIZE        3328
#define IrisDecode_H264_NUM_FRM_INFO        66
#define IrisDecode_SIZE_SEI_USERDATA            4096
#define IrisDecode_SIZE_ARP 9728u
#define IrisDecode_SIZE_SLIST_BUF_H265 (1024u)
#define IrisDecode_NUM_SLIST_BUF_H265 (80 + 20)
#define IrisDecode_H265_NUM_FRM_INFO (48)
#define IrisDecode_H265_DISPLAY_BUF_SIZE (3072)
#define IrisDecode_H265_NUM_TILE_ROW 128
#define IrisDecode_H265_NUM_TILE_COL 32
#define IrisDecode_H265_NUM_TILE (IrisDecode_H265_NUM_TILE_ROW * IrisDecode_H265_NUM_TILE_COL + 1)
#define IrisDecode_VP9_NUM_FRAME_INFO_BUF 32
#define IrisDecode_VP9_NUM_PROBABILITY_TABLE_BUF (IrisDecode_VP9_NUM_FRAME_INFO_BUF + 4)
#define IrisDecode_VP9_PROB_TABLE_SIZE (3840)
#define IrisDecode_MAX_SUPERFRAME_HEADER_LEN (34)
#define IrisDecode_VP9_UDC_HEADER_BUF_SIZE    (3 * 128)
#define IrisDecode_CCE_TILE_OFFSET_SIZE IrisDecodeAlign(32 * 4 * 4, IrisDecode_BUFFER_ALIGNMENT_32_BYTES)
#define IrisDecode_VP9_FRAME_INFO_BUF_SIZE (6144)
#define IrisDecode_SIZE_AV1D_SEQUENCE_HEADER 768
#define IrisDecode_SIZE_AV1D_METADATA        512
#define IrisDecode_AV1D_NUM_HW_PIC_BUF    16
#define IrisDecode_SIZE_AV1D_TILE_OFFSET     65536
#define IrisDecode_SIZE_AV1D_QM              3328
#define IrisDecode_AV1D_NUM_FRAME_HEADERS 16
#define IrisDecode_SIZE_AV1D_FRAME_HEADER    1280
#define IrisDecode_SIZE_AV1D_PROB_TABLE      22784
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_Y_TILE_HEIGHT (8)
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_UV_TILE_WIDTH (16)
#define IrisDecode_HFI_ALIGNMENT_4096      4096
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_Y_TILE_HEIGHT (4)
#define IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_UV_TILE_WIDTH (24)

#define IRIS_VPP_PIPES 4u
static inline GPU_U32 IrisDecodeBin(GPU_U32 width, GPU_U32 height, GPU_U32 codec)
{
    GPU_U32 yuv = IrisDecodeMax(width * height, IrisDecode_BIN_BUFFER_THRESHOLD) * 3 / 2;
    GPU_U32 header = (codec == 1 || codec == 5) ? yuv : yuv * 2;
    GPU_U32 residual = yuv * 4 - header;
    return (IrisDecodeAlign(header / IRIS_VPP_PIPES, IrisDecode_DMA_ALIGNMENT) +
            IrisDecodeAlign(residual / IRIS_VPP_PIPES, IrisDecode_DMA_ALIGNMENT)) * IRIS_VPP_PIPES;
}

static inline GPU_U32 IrisDecode_hfi_buffer_comv_h264d(GPU_U32 frame_width, GPU_U32 frame_height, GPU_U32 _comv_bufcount)
{
    GPU_U32 frame_height_in_mbs = IrisDecodeCeil(frame_height, 16);
    GPU_U32 frame_width_in_mbs = IrisDecodeCeil(frame_width, 16);
    GPU_U32 col_zero_aligned_width = (frame_width_in_mbs << 2);
    GPU_U32 col_mv_aligned_width = (frame_width_in_mbs << 7);
    GPU_U32 col_zero_size, size_colloc;

    col_mv_aligned_width = IrisDecodeAlign(col_mv_aligned_width, 16);
    col_zero_aligned_width = IrisDecodeAlign(col_zero_aligned_width, 16);
    col_zero_size = col_zero_aligned_width *
            ((frame_height_in_mbs + 1) >> 1);
    col_zero_size = IrisDecodeAlign(col_zero_size, 64);
    col_zero_size <<= 1;
    col_zero_size = IrisDecodeAlign(col_zero_size, 512);
    size_colloc = col_mv_aligned_width * ((frame_height_in_mbs + 1) >> 1);
    size_colloc = IrisDecodeAlign(size_colloc, 64);
    size_colloc <<= 1;
    size_colloc = IrisDecodeAlign(size_colloc, 512);
    size_colloc += (col_zero_size + IrisDecode_SIZE_H264D_BUFTAB_T * 2);
    return (size_colloc * (_comv_bufcount)) + 512;
}

static inline GPU_U32 IrisDecode_hfi_buffer_comv_h265d(GPU_U32 frame_width, GPU_U32 frame_height, GPU_U32 _comv_bufcount)
{
    GPU_U32 frame_height_in_mbs = (frame_height + 15) >> 4;
    GPU_U32 frame_width_in_mbs = (frame_width + 15) >> 4;
    GPU_U32 _size;

    _size = IrisDecodeAlign(((frame_width_in_mbs * frame_height_in_mbs) << 8), 512);
    return (_size * (_comv_bufcount)) + 512;
}

static inline GPU_U32 IrisDecode_num_lcu(GPU_U32 frame_width, GPU_U32 frame_height, GPU_U32 lcu_size)
{
    return ((frame_width + lcu_size - 1) / lcu_size) *
        ((frame_height + lcu_size - 1) / lcu_size);
}

static inline GPU_U32 IrisDecode_hfi_buffer_comv_av1d(GPU_U32 frame_width, GPU_U32 frame_height, GPU_U32 comv_bufcount)
{
    GPU_U32 size;

    size =  2 * IrisDecodeAlign(IrisDecodeMax(IrisDecode_num_lcu(frame_width, frame_height, 64) *
              IrisDecode_AV1D_SIZE_BSE_COL_MV_64x64,
              IrisDecode_num_lcu(frame_width, frame_height, 128) *
              IrisDecode_AV1D_SIZE_BSE_COL_MV_128x128),
              IrisDecode_DMA_ALIGNMENT);
    size *= comv_bufcount;
    return size;
}

static inline GPU_U32 IrisDecode_size_h264d_bse_cmd_buf(GPU_U32 frame_height)
{
    GPU_U32 height = IrisDecodeAlign(frame_height, 32);
    return IrisDecodeMin((IrisDecodeCeil(height, 16) * 48), IrisDecode_H264D_MAX_SLICE) *
        IrisDecode_SIZE_H264D_BSE_CMD_PER_BUF;
}

static inline GPU_U32 IrisDecode_size_h264d_vpp_cmd_buf(GPU_U32 frame_height)
{
    GPU_U32 size, height = IrisDecodeAlign(frame_height, 32);

    size = IrisDecodeMin((IrisDecodeCeil(height, 16) * 48), IrisDecode_H264D_MAX_SLICE) *
            IrisDecode_SIZE_H264D_VPP_CMD_PER_BUF;
    return size > IrisDecode_VPP_CMD_MAX_SIZE ? IrisDecode_VPP_CMD_MAX_SIZE : size;
}

static inline GPU_U32 IrisDecode_hfi_buffer_non_comv_h264d(GPU_U32 frame_height)
{
    GPU_U32 size_bse = IrisDecode_size_h264d_bse_cmd_buf(frame_height);
    GPU_U32 size_vpp = IrisDecode_size_h264d_vpp_cmd_buf(frame_height);
    GPU_U32 size = IrisDecodeAlign(size_bse, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(size_vpp, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_SIZE_HW_PIC(IrisDecode_SIZE_H264D_HW_PIC_T), IrisDecode_DMA_ALIGNMENT);
    return IrisDecodeAlign(size, IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_hfi_buffer_non_comv_h265d(GPU_U32 frame_width, GPU_U32 frame_height)
{
    GPU_U32 blocks = (IrisDecodeAlign(frame_width, IrisDecode_LCU_MAX_SIZE_PELS) / IrisDecode_LCU_MIN_SIZE_PELS) *
                     (IrisDecodeAlign(frame_height, IrisDecode_LCU_MAX_SIZE_PELS) / IrisDecode_LCU_MIN_SIZE_PELS);
    GPU_U32 slices = IrisDecodeMin(IrisDecodeAlign(blocks * IrisDecode_NUM_HW_PIC_BUF, IrisDecode_DMA_ALIGNMENT),
                                  IrisDecode_H265D_MAX_SLICE + 1);
    GPU_U32 _size_bse = 2 * slices * IrisDecode_SIZE_H265D_BSE_CMD_PER_BUF;
    GPU_U32 _size_vpp = IrisDecodeMin(2 * IrisDecodeAlign(slices, 4) * IrisDecode_SIZE_H265D_VPP_CMD_PER_BUF,
                                     IrisDecode_VPP_CMD_MAX_SIZE);
    GPU_U32 _size = IrisDecodeAlign(_size_bse, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(_size_vpp, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_NUM_HW_PIC_BUF * 20 * 22 * 4, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(4 * blocks, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_SIZE_HW_PIC(IrisDecode_SIZE_H265D_HW_PIC_T), IrisDecode_DMA_ALIGNMENT) +
        IrisDecode_HDR10_HIST_EXTRADATA_SIZE;
    return IrisDecodeAlign(_size, IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_fe_top_data(GPU_U32 frame_width)
{
    return IrisDecode_MAX_FE_NBR_DATA_LUMA_LINE_BUFFER_SIZE * IrisDecodeAlign(frame_width, 16) * 3;
}

static inline GPU_U32 IrisDecode_size_h264d_lb_fe_top_ctrl(GPU_U32 frame_width)
{
    return IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE * IrisDecodeCeil(frame_width, 16);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_fe_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE * IrisDecodeCeil(frame_height, 16);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_se_top_ctrl(GPU_U32 frame_width)
{
    return IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE * IrisDecodeCeil(frame_width, 16);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_se_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE * IrisDecodeCeil(frame_height, 16);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_pe_top_data(GPU_U32 frame_width)
{
    return IrisDecode_MAX_PE_NBR_DATA_LCU64_LINE_BUFFER_SIZE * IrisDecodeCeil(frame_width, 16);
}

static inline GPU_U32 IrisDecode_size_h264d_lb_vsp_top(GPU_U32 frame_width)
{
    return (IrisDecodeCeil(frame_width, 16) << 7);
}

static inline GPU_U32 IrisDecodeReconMetadata16(GPU_U32 frame_height)
{
    return IrisDecodeAlign(frame_height, 16) * 32;
}

static inline GPU_U32 IrisDecodeQpSize(GPU_U32 frame_width, GPU_U32 frame_height)
{
    return IrisDecodeCeil(frame_width, 64) * IrisDecodeCeil(frame_height, 64) * 128;
}

static inline GPU_U32 IrisDecode_size_vpss_lb(GPU_U32 frame_width, GPU_U32 frame_height)
{
    GPU_U32 top = (IrisDecodeCeil(frame_width, 32) + IrisDecode_MAX_TILE_COLUMNS - 1) * 256;
    GPU_U32 left = IrisDecodeAlign(frame_height, 8) * 32;
    return 2 * (IrisDecodeMax(top, left) + left);
}

static inline GPU_U32 IrisDecode_hfi_buffer_line_h264d(GPU_U32 frame_width, GPU_U32 frame_height)
{
    GPU_U32 size;

    size = IrisDecodeAlign(IrisDecode_size_h264d_lb_fe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_fe_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_fe_left_ctrl(frame_height), IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_se_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_se_left_ctrl(frame_height), IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_pe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h264d_lb_vsp_top(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecodeReconMetadata16(frame_height), IrisDecode_DMA_ALIGNMENT) * 2 +
        IrisDecodeAlign(IrisDecodeQpSize(frame_width, frame_height), IrisDecode_DMA_ALIGNMENT);
    size = IrisDecodeAlign(size, IrisDecode_DMA_ALIGNMENT);
    return IrisDecodeAlign((size + IrisDecode_size_vpss_lb(frame_width, frame_height)), IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_size_h265d_lb_fe_top_data(GPU_U32 frame_width)
{
    return IrisDecode_MAX_FE_NBR_DATA_LUMA_LINE_BUFFER_SIZE *
        (IrisDecodeAlign(frame_width, 64) + 8) * 2;
}

static inline GPU_U32 IrisDecode_size_h265d_lb_fe_top_ctrl(GPU_U32 frame_width)
{
    return IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE *
        (IrisDecodeAlign(frame_width, IrisDecode_LCU_MAX_SIZE_PELS) / IrisDecode_LCU_MIN_SIZE_PELS);
}

static inline GPU_U32 IrisDecode_size_h265d_lb_fe_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE *
        (IrisDecodeAlign(frame_height, IrisDecode_LCU_MAX_SIZE_PELS) / IrisDecode_LCU_MIN_SIZE_PELS);
}

static inline GPU_U32 IrisDecode_size_h265d_lb_se_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecodeMax(((frame_height + 16 - 1) / 8) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE,
        IrisDecodeMax(((frame_height + 32 - 1) / 8) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE,
        ((frame_height + 64 - 1) / 8) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE));
}

static inline GPU_U32 IrisDecode_size_h265d_lb_se_top_ctrl(GPU_U32 frame_width)
{
    return (IrisDecode_LCU_MAX_SIZE_PELS / 8 * (128 / 8)) * ((frame_width + 15) >> 4);
}

static inline GPU_U32 IrisDecode_size_h265d_lb_pe_top_data(GPU_U32 frame_width)
{
    return IrisDecode_MAX_PE_NBR_DATA_LCU64_LINE_BUFFER_SIZE *
        (IrisDecodeAlign(frame_width, IrisDecode_LCU_MIN_SIZE_PELS) / IrisDecode_LCU_MIN_SIZE_PELS);
}

static inline GPU_U32 IrisDecode_size_h265d_lb_vsp_top(GPU_U32 frame_width)
{
    return ((frame_width + 63) >> 6) * 128;
}

static inline GPU_U32 IrisDecode_size_h265d_lb_vsp_left(GPU_U32 frame_height)
{
    return ((frame_height + 63) >> 6) * 128;
}

static inline GPU_U32 IrisDecode_hfi_buffer_line_h265d(GPU_U32 frame_width, GPU_U32 frame_height)
{
    GPU_U32 _size;

    _size = IrisDecodeAlign(IrisDecode_size_h265d_lb_fe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_fe_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_fe_left_ctrl(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_se_left_ctrl(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_se_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_pe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_vsp_top(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_h265d_lb_vsp_left(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecodeReconMetadata16(frame_height),
              IrisDecode_DMA_ALIGNMENT) * 4 +
        IrisDecodeAlign(IrisDecodeQpSize(frame_width, frame_height), IrisDecode_DMA_ALIGNMENT);
    return IrisDecodeAlign((_size + IrisDecode_size_vpss_lb(frame_width, frame_height)), IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_size_vpxd_lb_fe_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecodeMax(((frame_height + 15) >> 4) *
             IrisDecode_MAX_FE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE,
             IrisDecodeMax(((frame_height + 31) >> 5) *
               IrisDecode_MAX_FE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE,
               ((frame_height + 63) >> 6) *
               IrisDecode_MAX_FE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE));
}

static inline GPU_U32 IrisDecode_size_vpxd_lb_se_left_ctrl(GPU_U32 frame_height)
{
    return IrisDecodeMax(((frame_height + 15) >> 4) *
             IrisDecode_MAX_SE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE,
             IrisDecodeMax(((frame_height + 31) >> 5) *
               IrisDecode_MAX_SE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE,
               ((frame_height + 63) >> 6) *
               IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE));
}

static inline GPU_U32 IrisDecode_size_vp9d_lb_vsp_top(GPU_U32 frame_width)
{
    return (((IrisDecodeAlign(IrisDecodeAlign(frame_width, 8), 64) >> 6) * 64 * 8) + 256);
}

static inline GPU_U32 IrisDecode_size_vpxd_lb_fe_top_ctrl(GPU_U32 frame_width)
{
    return ((IrisDecodeAlign(frame_width, 64) + 8) * 10 * 2);
}

static inline GPU_U32 IrisDecode_size_vpxd_lb_recon_dma_metadata_wr(GPU_U32 frame_height)
{
    return IrisDecodeAlign((IrisDecodeAlign(frame_height, 8) / (4 / 2)) * 64,
        IrisDecode_BUFFER_ALIGNMENT_32_BYTES);
}

static inline GPU_U32 IrisDecode_size_vpxd_lb_se_top_ctrl(GPU_U32 frame_width)
{
    return ((frame_width + 15) >> 4) * IrisDecode_MAX_FE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE;
}

static inline GPU_U32 IrisDecode_size_vp9d_lb_pe_top_data(GPU_U32 frame_width)
{
    return ((IrisDecodeAlign(IrisDecodeAlign(frame_width, 8), 64) >> 6) * 176);
}

static inline GPU_U32 IrisDecode_size_vp9d_lb_fe_top_data(GPU_U32 frame_width)
{
    return (IrisDecodeAlign(IrisDecodeAlign(frame_width, 8), 64) + 8) * 10 * 2;
}

static inline GPU_U32 IrisDecode_hfi_buffer_line_vp9d(GPU_U32 frame_width, GPU_U32 frame_height)
{
    return IrisDecodeAlign(IrisDecode_size_vpxd_lb_fe_left_ctrl(frame_height), IrisDecode_DMA_ALIGNMENT) *
        IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_vpxd_lb_se_left_ctrl(frame_height), IrisDecode_DMA_ALIGNMENT) *
        IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_vp9d_lb_vsp_top(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_vpxd_lb_fe_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        2 * IrisDecodeAlign(IrisDecode_size_vpxd_lb_recon_dma_metadata_wr(frame_height),
              IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_vpxd_lb_se_top_ctrl(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_vp9d_lb_pe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_vp9d_lb_fe_top_data(frame_width), IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecodeQpSize(frame_width, frame_height), IrisDecode_DMA_ALIGNMENT) +
        IrisDecode_size_vpss_lb(frame_width, frame_height);
}

static inline GPU_U32 IrisDecode_size_av1d_lb_fe_top_data(GPU_U32 frame_width)
{
    return (IrisDecodeAlign(frame_width, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) *
        ((IrisDecode_BITS_PER_PIX * IrisDecode_NUM_LINES_LUMA) >> 3) +
          IrisDecodeAlign(frame_width, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) / 2 *
        ((IrisDecode_BITS_PER_PIX * IrisDecode_NUM_LINES_CHROMA) >> 3) * 2);
}

static inline GPU_U32 IrisDecode_size_av1d_lb_fe_top_ctrl(GPU_U32 frame_width)
{
    return (IrisDecode_NUM_CTRL_PACK_LCU * ((frame_width + IrisDecode_AV1D_LCU_MIN_SIZE_PELS - 1) /
        IrisDecode_AV1D_LCU_MIN_SIZE_PELS) * IrisDecode_BITS_PER_CTRL_PACK / 8);
}

static inline GPU_U32 IrisDecode_size_av1d_lb_fe_left_data(GPU_U32 frame_height)
{
    return (32 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 16) +
        16 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) / 2 +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 8) * 2 +
        24 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 16) +
        24 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) / 2 +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 12) * 2 +
        24 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 16) +
        16 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 16) +
        16 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) / 2 +
              IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
              IrisDecode_AV1D_LCU_MIN_SIZE_PELS * 12) * 2);
}

static inline GPU_U32 IrisDecode_size_av1d_lb_fe_left_ctrl(GPU_U32 frame_height)
{
    return (16 * ((IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) / 16) +
        (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
         IrisDecode_AV1D_LCU_MIN_SIZE_PELS)) +
         3 * 16 * (IrisDecodeAlign(frame_height, IrisDecode_AV1D_LCU_MAX_SIZE_PELS) /
         IrisDecode_AV1D_LCU_MIN_SIZE_PELS));
}

static inline GPU_U32 IrisDecode_size_av1d_lb_se_left_ctrl(GPU_U32 frame_height)
{
    return (IrisDecodeMax(((frame_height + 15) / 16) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE,
        IrisDecodeMax(((frame_height + 31) / 32) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU32_LINE_BUFFER_SIZE,
        ((frame_height + 63) / 64) *
        IrisDecode_MAX_SE_NBR_CTRL_LCU64_LINE_BUFFER_SIZE)));
}

static inline GPU_U32 IrisDecode_size_av1d_lb_se_top_ctrl(GPU_U32 frame_width)
{
    return (((frame_width + 7) / 8) * IrisDecode_MAX_SE_NBR_CTRL_LCU16_LINE_BUFFER_SIZE);
}

static inline GPU_U32 IrisDecode_size_av1d_lb_pe_top_data(GPU_U32 frame_width)
{
    return (IrisDecodeMax(((frame_width + 15) / 16) *
        IrisDecode_MAX_PE_NBR_DATA_LCU16_LINE_BUFFER_SIZE,
        IrisDecodeMax(((frame_width + 31) / 32) *
        IrisDecode_MAX_PE_NBR_DATA_LCU32_LINE_BUFFER_SIZE,
        ((frame_width + 63) / 64) *
        IrisDecode_MAX_PE_NBR_DATA_LCU64_LINE_BUFFER_SIZE)));
}

static inline GPU_U32 IrisDecode_size_av1d_lb_vsp_top(GPU_U32 frame_width)
{
    return (IrisDecodeMax(((frame_width + 63) / 64) * 1280,
            ((frame_width + 127) / 128) * IrisDecode_MAX_HEIGHT));
}

static inline GPU_U32 IrisDecode_size_av1d_lb_recon_dma_metadata_wr(GPU_U32 frame_height)
{
    return IrisDecodeAlign(frame_height, 8) * 32;
}

static inline GPU_U32 IrisDecodeAv1Opb(GPU_U32 width)
{
    GPU_U32 nv12 = IrisDecodeCeil(IrisDecodeAlign(width, 128), IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_Y_TILE_WIDTH);
    GPU_U32 tp10 = IrisDecodeCeil(IrisDecodeAlign(width, 192) * 4 / 3, IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_Y_TILE_WIDTH);
    return (IrisDecodeMax(nv12, tp10) + IrisDecode_AV1D_MAX_TILE_COLS - 1) * IrisDecode_UBWC_TILE_SIZE;
}

static inline GPU_U32 IrisDecode_hfi_buffer_line_av1d(GPU_U32 frame_width, GPU_U32 frame_height)
{

    GPU_U32 size;

    size = IrisDecodeAlign(IrisDecode_size_av1d_lb_fe_top_data(frame_width),
             IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_fe_top_ctrl(frame_width),
              IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_fe_left_data(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_fe_left_ctrl(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_se_left_ctrl(frame_height),
              IrisDecode_DMA_ALIGNMENT) * IRIS_VPP_PIPES +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_se_top_ctrl(frame_width),
              IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_pe_top_data(frame_width),
              IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_vsp_top(frame_width),
              IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_size_av1d_lb_recon_dma_metadata_wr(frame_height), IrisDecode_DMA_ALIGNMENT) * 2 +
        IrisDecodeAlign(IrisDecodeQpSize(frame_width, frame_height), IrisDecode_DMA_ALIGNMENT);
    size = IrisDecodeAlign(size + IrisDecodeAv1Opb(frame_width), IrisDecode_DMA_ALIGNMENT);
    return IrisDecodeAlign(size + IrisDecode_size_vpss_lb(frame_width, frame_height), IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_hfi_buffer_persist_h264d(void)
{
    return IrisDecodeAlign(IrisDecode_SIZE_SLIST_BUF_H264 * IrisDecode_NUM_SLIST_BUF_H264 +
            IrisDecode_H264_DISPLAY_BUF_SIZE * IrisDecode_H264_NUM_FRM_INFO +
            IrisDecode_NUM_HW_PIC_BUF * (IrisDecode_SIZE_SEI_USERDATA + IrisDecode_SIZE_ARP),
            IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_hfi_buffer_persist_h265d(void)
{
    return IrisDecodeAlign((IrisDecode_SIZE_SLIST_BUF_H265 * IrisDecode_NUM_SLIST_BUF_H265 +
              IrisDecode_H265_NUM_FRM_INFO * IrisDecode_H265_DISPLAY_BUF_SIZE +
              IrisDecode_H265_NUM_TILE * sizeof(GPU_U32) +
              IrisDecode_NUM_HW_PIC_BUF * (IrisDecode_SIZE_SEI_USERDATA + IrisDecode_SIZE_ARP)),
             IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_hfi_buffer_persist_vp9d(void)
{
    return IrisDecodeAlign(IrisDecode_VP9_NUM_PROBABILITY_TABLE_BUF * IrisDecode_VP9_PROB_TABLE_SIZE, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecodeCeil(8192, 64) * IrisDecodeCeil(4320, 64) * 8 * 8 * 2 * 8, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_MAX_SUPERFRAME_HEADER_LEN, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_VP9_UDC_HEADER_BUF_SIZE, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_VP9_NUM_FRAME_INFO_BUF * IrisDecode_CCE_TILE_OFFSET_SIZE, IrisDecode_DMA_ALIGNMENT) +
        IrisDecodeAlign(IrisDecode_VP9_NUM_FRAME_INFO_BUF * IrisDecode_VP9_FRAME_INFO_BUF_SIZE, IrisDecode_DMA_ALIGNMENT) +
        IrisDecode_HDR10_HIST_EXTRADATA_SIZE;
}

static inline GPU_U32 IrisDecode_hfi_buffer_persist_av1d(void)
{
    return IrisDecodeAlign(IrisDecode_SIZE_AV1D_SEQUENCE_HEADER * 2 + IrisDecode_SIZE_AV1D_METADATA +
        IrisDecode_AV1D_NUM_HW_PIC_BUF * (IrisDecode_SIZE_AV1D_TILE_OFFSET + IrisDecode_SIZE_AV1D_QM +
            IrisDecode_SIZE_ARP + IrisDecode_SIZE_AV1D_METADATA) +
        IrisDecode_AV1D_NUM_FRAME_HEADERS * (IrisDecode_SIZE_AV1D_FRAME_HEADER + 2 * IrisDecode_SIZE_AV1D_PROB_TABLE) +
        IrisDecode_HDR10_HIST_EXTRADATA_SIZE, IrisDecode_DMA_ALIGNMENT);
}

static inline GPU_U32 IrisDecode_ubwc_metadata(GPU_U32 width, GPU_U32 height, GPU_U32 tile_width, GPU_U32 tile_height)
{
    GPU_U32 stride = IrisDecodeAlign(IrisDecodeCeil(width, tile_width), 64);
    GPU_U32 lines = IrisDecodeAlign(IrisDecodeCeil(height, tile_height), 16);
    return IrisDecodeAlign(stride * lines, IrisDecode_HFI_ALIGNMENT_4096);
}

static inline GPU_U32 IrisDecode_size_av1d_ibc_ubwc(GPU_U32 width, GPU_U32 height, int tp10)
{
    GPU_U32 stride = tp10 ? IrisDecodeAlign(IrisDecodeAlign(width, 192) * 4 / 3, 256) : IrisDecodeAlign(width, 128);
    GPU_U32 height_alignment = tp10 ? 16 : 32;
    GPU_U32 uv_width = (width + 1) >> 1, uv_height = (height + 1) >> 1;
    GPU_U32 y_bytes = IrisDecodeAlign(stride * IrisDecodeAlign(height, height_alignment), IrisDecode_HFI_ALIGNMENT_4096);
    GPU_U32 uv_bytes = IrisDecodeAlign(stride * IrisDecodeAlign(uv_height, height_alignment), IrisDecode_HFI_ALIGNMENT_4096);
    GPU_U32 tile_height = tp10 ? IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_Y_TILE_HEIGHT :
        IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_Y_TILE_HEIGHT;
    GPU_U32 y_tile_width = tp10 ? IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_Y_TILE_WIDTH :
        IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_Y_TILE_WIDTH;
    GPU_U32 uv_tile_width = tp10 ? IrisDecode_HFI_COLOR_FORMAT_YUV420_TP10_UBWC_UV_TILE_WIDTH :
        IrisDecode_HFI_COLOR_FORMAT_YUV420_NV12_UBWC_UV_TILE_WIDTH;
    return y_bytes + uv_bytes + IrisDecode_ubwc_metadata(width, height, y_tile_width, tile_height) +
        IrisDecode_ubwc_metadata(uv_width, uv_height, uv_tile_width, tile_height);
}
