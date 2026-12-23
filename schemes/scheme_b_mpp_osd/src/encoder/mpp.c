/*
 * mpp.c —— RK3568 MPP 硬件 H.264 编码器（EncoderDevice 的一个实现）
 *
 * 只依赖：
 *   - encoder_manager.h / frame.h（通用接口）
 *   - rockchip MPP 头文件
 * 不包含任何 V4L2 类型，采集层与编码层通过 dmabuf fd 交接。
 *
 * 输出：
 *   - 配了 on_packet：每段码流回调给上层（用于推流）
 *   - 没配：写 out_path 指向的文件
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "encoder_manager.h"
#include "metrics.h"

#include <rk_mpi.h>
#include <rk_venc_cfg.h>
#include <rk_venc_cmd.h>
#include <rk_venc_rc.h>
#include <rk_mpi_cmd.h>
#include <mpp_buffer.h>
#include <mpp_frame.h>
#include <mpp_packet.h>
#include <mpp_meta.h>

#define MAX_IMPORT 8

typedef struct
{
    int       fd;
    size_t    size;
    MppBuffer buf;
} ImportSlot;

typedef struct
{
    MppCtx      ctx;
    MppApi     *mpi;
    MppEncCfg   cfg;
    FILE       *fp;

    encoder_packet_cb on_packet;
    void       *user;

    ImportSlot  slots[MAX_IMPORT];
    int         slot_cnt;

    /* 由 overlay 模块创建，本编码器只借用，不释放 */
    MppEncOSDData *osd_data;

    int width;
    int height;
    int hor_stride;
    int ver_stride;
    int fps;
    int bitrate;
    int gop;

    int frames;
    size_t bytes;
} MppEnc;

static MppEnc g_mpp_priv;

#define CFG_SET(cfg, key, val)                                              \
    do {                                                                    \
        MPP_RET r_ = mpp_enc_cfg_set_s32((cfg), (key), (val));              \
        if (r_ != MPP_OK)                                                   \
            fprintf(stderr, "  cfg %-20s = %-10d ret=%d\n",                 \
                    (key), (int)(val), (int)r_);                            \
    } while (0)

static void mpp_drain(MppEnc *p)
{
    for (;;)
    {
        MppPacket pkt = NULL;
        void *pos;
        size_t len;

        if (p->mpi->encode_get_packet(p->ctx, &pkt) != MPP_OK || !pkt)
            break;

        pos = mpp_packet_get_pos(pkt);
        len = mpp_packet_get_length(pkt);

        if (pos && len)
        {
            metrics_enc_pkt(len);
            if (p->on_packet)
            {
                p->on_packet(p->user, (const uint8_t *)pos, len, 0);
                p->bytes += len;
            }
            else if (p->fp)
            {
                fwrite(pos, 1, len, p->fp);
                p->bytes += len;
            }
        }
        mpp_packet_deinit(&pkt);
    }
}

static int mpp_get_buffer(MppEnc *p, const VideoFrame *frame, MppBuffer *out)
{
    MppBufferInfo info;
    MppBuffer buf = NULL;
    MPP_RET ret;
    int i;

    for (i = 0; i < p->slot_cnt; i++)
    {
        if (p->slots[i].fd == frame->fd)
        {
            *out = p->slots[i].buf;
            return 0;
        }
    }

    if (p->slot_cnt >= MAX_IMPORT)
    {
        fprintf(stderr, "too many dmabuf fd (max %d)\n", MAX_IMPORT);
        return -1;
    }

    memset(&info, 0, sizeof(info));
    info.type  = MPP_BUFFER_TYPE_EXT_DMA;
    info.fd    = frame->fd;
    info.size  = frame->size;
    info.index = frame->index;

    ret = mpp_buffer_import(&buf, &info);
    if (ret != MPP_OK || !buf)
    {
        fprintf(stderr, "mpp_buffer_import(fd=%d, size=%zu) ret=%d\n",
                frame->fd, frame->size, (int)ret);
        return -1;
    }

    p->slots[p->slot_cnt].fd   = frame->fd;
    p->slots[p->slot_cnt].size = frame->size;
    p->slots[p->slot_cnt].buf  = buf;
    p->slot_cnt++;

    printf("mpp  : import fd=%d size=%zu (#%d)\n",
           frame->fd, frame->size, p->slot_cnt);
    *out = buf;
    return 0;
}

static int mpp_init_encoder(struct EncoderDevice *self, const EncoderConfig *cfg)
{
    MppEnc *p = (MppEnc *)self->p_priv;
    MPP_RET ret;

    memset(p, 0, sizeof(*p));
    p->width      = cfg->width;
    p->height     = cfg->height;
    p->hor_stride = (cfg->width + 15) & ~15;
    p->ver_stride = cfg->height;          /* 数据实际按 height 行存放 */
    p->fps        = cfg->fps > 0 ? cfg->fps : 15;
    p->bitrate    = cfg->bitrate > 0 ? cfg->bitrate : 2000000;
    p->gop        = cfg->gop > 0 ? cfg->gop : p->fps;
    p->osd_data   = NULL;
    p->on_packet  = cfg->on_packet;
    p->user       = cfg->user;

    if (!p->on_packet)
    {
        p->fp = fopen(cfg->out_path, "wb");
        if (!p->fp)
        {
            perror("open output");
            return -1;
        }
    }

    ret = mpp_create(&p->ctx, &p->mpi);
    if (ret != MPP_OK)
    {
        fprintf(stderr, "mpp_create ret=%d\n", (int)ret);
        goto err_close;
    }

    ret = mpp_init(p->ctx, MPP_CTX_ENC, MPP_VIDEO_CodingAVC);
    if (ret != MPP_OK)
    {
        fprintf(stderr, "mpp_init ret=%d\n", (int)ret);
        goto err_destroy;
    }

    ret = mpp_enc_cfg_init(&p->cfg);
    if (ret != MPP_OK)
    {
        fprintf(stderr, "mpp_enc_cfg_init ret=%d\n", (int)ret);
        goto err_destroy;
    }

    CFG_SET(p->cfg, "prep:width",      p->width);
    CFG_SET(p->cfg, "prep:height",     p->height);
    CFG_SET(p->cfg, "prep:hor_stride", p->hor_stride);
    CFG_SET(p->cfg, "prep:ver_stride", p->ver_stride);
    CFG_SET(p->cfg, "prep:format",     MPP_FMT_YUV420SP);
    CFG_SET(p->cfg, "codec:type",      MPP_VIDEO_CodingAVC);

    CFG_SET(p->cfg, "rc:mode",         MPP_ENC_RC_MODE_CBR);
    CFG_SET(p->cfg, "rc:bps_target",   p->bitrate);
    CFG_SET(p->cfg, "rc:bps_max",      p->bitrate * 3 / 2);
    CFG_SET(p->cfg, "rc:bps_min",      p->bitrate / 2);
    CFG_SET(p->cfg, "rc:fps_in_flex",    0);
    CFG_SET(p->cfg, "rc:fps_in_num",     p->fps);
    CFG_SET(p->cfg, "rc:fps_in_denorm",  1);
    CFG_SET(p->cfg, "rc:fps_out_flex",   0);
    CFG_SET(p->cfg, "rc:fps_out_num",    p->fps);
    CFG_SET(p->cfg, "rc:fps_out_denorm", 1);
    CFG_SET(p->cfg, "rc:gop",            p->gop);
    CFG_SET(p->cfg, "rc:qp_init",        26);
    CFG_SET(p->cfg, "rc:qp_max",         40);
    CFG_SET(p->cfg, "rc:qp_min",         10);
    CFG_SET(p->cfg, "h264:profile",      100);
    CFG_SET(p->cfg, "h264:level",        40);

    ret = p->mpi->control(p->ctx, MPP_ENC_SET_CFG, p->cfg);
    if (ret != MPP_OK)
    {
        fprintf(stderr, "MPP_ENC_SET_CFG ret=%d\n", (int)ret);
        goto err_cfg;
    }

    printf("mpp  : %s %dx%d (stride %dx%d), %d fps, %d bps, gop %d\n",
           p->on_packet ? "<packet-callback>" : cfg->out_path,
           p->width, p->height,
           p->hor_stride, p->ver_stride,
           p->fps, p->bitrate, p->gop);
    return 0;

err_cfg:
    mpp_enc_cfg_deinit(p->cfg);
    p->cfg = NULL;
err_destroy:
    mpp_destroy(p->ctx);
    p->ctx = NULL;
    p->mpi = NULL;
err_close:
    if (p->fp)
    {
        fclose(p->fp);
        p->fp = NULL;
    }
    return -1;
}

static int mpp_set_osd(struct EncoderDevice *self, const EncoderOsdConfig *osd)
{
    MppEnc *p = (MppEnc *)self->p_priv;
    MPP_RET ret;

    if (!p || !p->ctx || !p->mpi || !osd ||
        !osd->osd_data || !osd->plt_cfg)
        return -1;

    ret = p->mpi->control(p->ctx, MPP_ENC_SET_OSD_PLT_CFG, osd->plt_cfg);
    if (ret != MPP_OK)
    {
        fprintf(stderr, "mpp  : MPP_ENC_SET_OSD_PLT_CFG ret=%d\n", (int)ret);
        return -1;
    }

    p->osd_data = (MppEncOSDData *)osd->osd_data;
    printf("mpp  : OSD enabled\n");
    return 0;
}

static int mpp_encode(struct EncoderDevice *self, const VideoFrame *frame)
{
    MppEnc *p = (MppEnc *)self->p_priv;
    MppBuffer buf = NULL;
    MppFrame mframe = NULL;
    MPP_RET ret;

    if (!p->ctx || !frame)
        return -1;

    if (mpp_get_buffer(p, frame, &buf) < 0)
        return -1;

    if (mpp_frame_init(&mframe) != MPP_OK)
    {
        fprintf(stderr, "mpp_frame_init failed\n");
        return -1;
    }

    mpp_frame_set_width(mframe,      frame->width);
    mpp_frame_set_height(mframe,     frame->height);
    mpp_frame_set_hor_stride(mframe, frame->hor_stride);
    mpp_frame_set_ver_stride(mframe, frame->ver_stride);
    mpp_frame_set_fmt(mframe,        MPP_FMT_YUV420SP);
    mpp_frame_set_buffer(mframe,     buf);
    mpp_frame_set_pts(mframe,        frame->pts);

    if (p->osd_data)
    {
        MppMeta meta = mpp_frame_get_meta(mframe);
        if (meta)
            mpp_meta_set_ptr(meta, KEY_OSD_DATA, p->osd_data);
        else
            fprintf(stderr, "mpp  : frame meta NULL, OSD skipped\n");
    }

    ret = p->mpi->encode_put_frame(p->ctx, mframe);
    mpp_frame_deinit(&mframe);   /* 编码器已取走帧信息，释放，避免每帧泄漏 */

    if (ret != MPP_OK)
    {
        fprintf(stderr, "encode_put_frame ret=%d\n", (int)ret);
        return -1;
    }

    /* 同步点：取到包说明硬件已经消费完这帧，采集层之后才能 QBUF */
    mpp_drain(p);

    p->frames++;
    if ((p->frames % 30) == 0)
        printf("mpp  : encoded %d frames, %zu bytes\n", p->frames, p->bytes);

    return 0;
}

static int mpp_flush(struct EncoderDevice *self)
{
    MppEnc *p = (MppEnc *)self->p_priv;
    MppFrame eos = NULL;

    if (!p->ctx)
        return -1;

    if (mpp_frame_init(&eos) == MPP_OK)
    {
        mpp_frame_set_eos(eos, 1);
        p->mpi->encode_put_frame(p->ctx, eos);
        mpp_frame_deinit(&eos);
    }
    mpp_drain(p);
    return 0;
}

static void mpp_close(struct EncoderDevice *self)
{
    MppEnc *p = (MppEnc *)self->p_priv;
    int i;

    if (p->fp)
        fflush(p->fp);

    for (i = 0; i < p->slot_cnt; i++)
    {
        if (p->slots[i].buf)
            mpp_buffer_put(p->slots[i].buf);
        p->slots[i].buf = NULL;
    }
    p->slot_cnt = 0;

    if (p->cfg)
        mpp_enc_cfg_deinit(p->cfg);
    if (p->ctx)
        mpp_destroy(p->ctx);

    if (p->fp)
        fclose(p->fp);

    printf("mpp  : done, %d frames, %zu bytes\n", p->frames, p->bytes);
}

EncoderDevice mpp_encoder_dev = {
    "mpp_h264",
    &g_mpp_priv,
    mpp_init_encoder,
    mpp_set_osd,
    mpp_encode,
    mpp_flush,
    mpp_close,
    NULL
};
