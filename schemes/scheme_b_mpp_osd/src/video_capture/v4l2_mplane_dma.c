/*
 * v4l2_mplane_dma.c —— RK3568 rkisp 多平面采集（DMA-BUF 零拷贝版）
 *
 * 用法：
 *   ./v4l2_mplane_dma /dev/video0 [save|nosave]
 *     save   （默认）导出 dmabuf 的同时做一次用户态映射，便于存 yuv 验证
 *     nosave 纯零拷贝模式：不 mmap，帧数据只通过 dmabuf fd 交给 MPP 编码
 *
 * 与 v4l2_mplane.c 的区别：
 *   每个平面在 QUERYBUF 之后增加一次 VIDIOC_EXPBUF，把驱动缓冲区导出成 dmabuf fd；
 *   后续 MPP 直接用这个 fd 做 mpp_buffer_import，实现 V4L2 → 编码器零拷贝。
 *
 * 说明：本内核（Linux 4.19 SDK）没有 dma-heap 也没有 ION，用户态拿不到可用的
 *      dmabuf 分配器，因此不采用 V4L2_MEMORY_DMABUF 入队，而是“驱动分配 + EXPBUF 导出”。
 *      两种方式对编码器而言都是 dmabuf，零拷贝效果一致。
 *
 * 编译：
 *   ~/bin/rk3568-gcc -O2 -Wall -static v4l2_mplane_dma.c -o v4l2_mplane_dma
 */

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <linux/types.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/mman.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <stdint.h>

#include "video_capture_manager.h"
#include "metrics.h"

typedef struct {
    int fd;
    int dmabuf_fd[MAX_BUF_COUNT][VIDEO_MAX_PLANES];  /* EXPBUF 导出的 dmabuf fd */
    void *bufs[MAX_BUF_COUNT][VIDEO_MAX_PLANES];     /* save 模式下的用户态映射，可为 NULL */
    size_t buf_len[MAX_BUF_COUNT][VIDEO_MAX_PLANES]; /* 每个平面的长度 */
    unsigned int nplanes;                            /* 当前格式的平面数 */
    int map_frames;                                  /* 1=mmap，AI CPU 兜底/调试用 */
    int save_frames;                                 /* 1=额外存 yuv 文件 */
    int frame_cnt;                                   /* 累计帧数，用作 pts */
    int buf_cnt;

    int width;                                       /* 协商后的图像宽 */
    int height;                                      /* 协商后的图像高 */
    int hor_stride;                                  /* 每行字节跨度 */
    int ver_stride;                                  /* 每平面实际行数（不等于 buf_len/stride） */

    int timeout_count;                               /* 连续 poll 超时次数，用于假死检测 */
} V4l2Dev,*PV4l2Dev;

#define CAPTURE_TIMEOUT_MS      3000             /* 连续 3 秒无帧判定为假死 */
#define CAPTURE_TIMEOUT_POLLS   (CAPTURE_TIMEOUT_MS / 100)
#define CAPTURE_RECOVER_WAIT_MS 2000             /* 重启流后等帧时间 */

/* ioctl 被信号打断时自动重试 */
static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}


int v4l2_dev_open(V4l2Dev *dev, const char *dev_name)
{
    memset(dev, 0, sizeof(V4l2Dev));
    dev->fd = open(dev_name, O_RDWR);
    if (dev->fd < 0)
    {
        perror("open");
        return -1;
    }

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (0 != xioctl(dev->fd, VIDIOC_QUERYCAP, &cap))
    {
        perror("VIDIOC_QUERYCAP");
        close(dev->fd);
        dev->fd = -1;
        return -1;
    }

    /* 多节点设备（如 rkisp）要以 device_caps 为准 */
    unsigned int caps = cap.capabilities;
    if (caps & V4L2_CAP_DEVICE_CAPS)
        caps = cap.device_caps;

    if ((caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE) == 0) {
        fprintf(stderr, "Error opening device %s: multi-planar video capture not supported.\n", dev_name);
        close(dev->fd);
        dev->fd = -1;
        return -1;
    }

    if ((caps & V4L2_CAP_STREAMING) == 0) {
        fprintf(stderr, "%s does not support streaming i/o\n", dev_name);
        close(dev->fd);
        dev->fd = -1;
        return -1;
    }
    return 0;
}

void v4l2_enum_formats(V4l2Dev *dev)
{
    int fd = dev->fd;
    struct v4l2_fmtdesc fmtdesc;
    struct v4l2_frmsizeenum fsenum;
    int fmt_index = 0;
    int frame_index;

    while (1)
    {
        memset(&fmtdesc, 0, sizeof(fmtdesc));
        fmtdesc.index = fmt_index;
        fmtdesc.type  = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        if (0 != xioctl(fd, VIDIOC_ENUM_FMT, &fmtdesc))
            break;

        frame_index = 0;
        while (1)
        {
            memset(&fsenum, 0, sizeof(fsenum));
            fsenum.pixel_format = fmtdesc.pixelformat;
            fsenum.index = frame_index;

            if (xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fsenum) == 0)
            {
                if (fsenum.type == V4L2_FRMSIZE_TYPE_DISCRETE)
                {
                    printf("format %s,0x%08X, framesize %d: %u x %u\n",
                           fmtdesc.description, fmtdesc.pixelformat,
                           frame_index, fsenum.discrete.width, fsenum.discrete.height);
                }
                else
                {
                    printf("format %s,0x%08X, stepwise: %u x %u ~ %u x %u, step %u x %u\n",
                           fmtdesc.description, fmtdesc.pixelformat,
                           fsenum.stepwise.min_width, fsenum.stepwise.min_height,
                           fsenum.stepwise.max_width, fsenum.stepwise.max_height,
                           fsenum.stepwise.step_width, fsenum.stepwise.step_height);
                    break;
                }
            }
            else
            {
                break;
            }
            frame_index++;
        }
        fmt_index++;
    }
}

int v4l2_set_fmt(V4l2Dev *dev, int w, int h, uint32_t pixfmt)
{
    int fd = dev->fd;
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width       = w;
    fmt.fmt.pix_mp.height      = h;
    fmt.fmt.pix_mp.pixelformat = pixfmt;
    fmt.fmt.pix_mp.field       = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes  = 1;      /* 输入提示，驱动会按格式覆盖 */

    if (0 != xioctl(fd, VIDIOC_S_FMT, &fmt))
    {
        perror("VIDIOC_S_FMT");
        return -1;
    }

    dev->nplanes = fmt.fmt.pix_mp.num_planes;
    dev->width      = fmt.fmt.pix_mp.width;
    dev->height     = fmt.fmt.pix_mp.height;
    dev->hor_stride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
    dev->ver_stride = fmt.fmt.pix_mp.height;   /* 数据实际按 height 行存放 */

    printf("set format ok: %u x %u, pixelformat=0x%08X, planes=%u\n",
           fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height,
           fmt.fmt.pix_mp.pixelformat, dev->nplanes);

    for (unsigned int p = 0; p < dev->nplanes; p++)
    {
        printf("  plane[%u]: sizeimage=%u, bytesperline=%u\n", p,
               fmt.fmt.pix_mp.plane_fmt[p].sizeimage,
               fmt.fmt.pix_mp.plane_fmt[p].bytesperline);
    }
    return 0;
}

/*
 * 申请缓冲区 + QUERYBUF + EXPBUF（本文件的核心改动）
 *
 * 与 mmap 版本相比，每个平面多做一步：VIDIOC_EXPBUF 把驱动缓冲区导出为 dmabuf fd。
 * 这些 fd 就是交给 MPP 的东西；用户态是否再 mmap 取决于 save_frames。
 */
int v4l2_req_export_bufs(V4l2Dev *dev)
{
    int fd = dev->fd;
    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof(rb));
    rb.count = MAX_BUF_COUNT;
    rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    rb.memory = V4L2_MEMORY_MMAP;       /* 缓冲区由驱动分配，随后导出为 dmabuf */

    if (0 != xioctl(fd, VIDIOC_REQBUFS, &rb))
    {
        perror("VIDIOC_REQBUFS");
        return -1;
    }
    dev->buf_cnt = rb.count;

    for (int i = 0; i < dev->buf_cnt; i++)
    {
        struct v4l2_buffer buf;
        struct v4l2_plane planes[VIDEO_MAX_PLANES];
        memset(&buf, 0, sizeof(buf));
        memset(planes, 0, sizeof(planes));

        buf.index    = i;
        buf.type     = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        buf.memory   = V4L2_MEMORY_MMAP;
        buf.m.planes = planes;
        buf.length   = dev->nplanes;

        if (0 != xioctl(fd, VIDIOC_QUERYBUF, &buf))
        {
            perror("VIDIOC_QUERYBUF");
            return -1;
        }

        for (unsigned int p = 0; p < dev->nplanes; p++)
        {
            dev->buf_len[i][p] = planes[p].length;

            /* ---- 新增：导出 dmabuf，供 MPP 使用 ---- */
            struct v4l2_exportbuffer exp;
            memset(&exp, 0, sizeof(exp));
            exp.type  = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            exp.index = i;
            exp.plane = p;
            exp.flags = O_CLOEXEC;

            if (0 != xioctl(fd, VIDIOC_EXPBUF, &exp))
            {
                perror("VIDIOC_EXPBUF");
                return -1;
            }
            dev->dmabuf_fd[i][p] = exp.fd;

            /* 映射 dmabuf 自身（不是 v4l2 的 mmap）：
             * AI 的 CPU 兜底读取源帧，调试存图也用它。 */
            if (dev->map_frames)
            {
                dev->bufs[i][p] = mmap(NULL, dev->buf_len[i][p],
                                       PROT_READ, MAP_SHARED,
                                       dev->dmabuf_fd[i][p], 0);
                if (dev->bufs[i][p] == MAP_FAILED)
                {
                    perror("mmap dmabuf");
                    dev->bufs[i][p] = NULL;
                    return -1;
                }
            }

            printf("buffer[%d] plane[%u]: len=%zu, dmabuf_fd=%d\n",
                   i, p, dev->buf_len[i][p], dev->dmabuf_fd[i][p]);
        }
    }
    printf("export %d buffers x %u planes ok\n", dev->buf_cnt, dev->nplanes);
    return 0;
}

int v4l2_queue_all_bufs(V4l2Dev *dev)
{
    int fd = dev->fd;
    for (int i = 0; i < dev->buf_cnt; ++i)
    {
        struct v4l2_buffer buf;
        struct v4l2_plane planes[VIDEO_MAX_PLANES];
        memset(&buf, 0, sizeof(buf));
        memset(planes, 0, sizeof(planes));

        buf.index    = i;
        buf.type     = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        buf.memory   = V4L2_MEMORY_MMAP;
        buf.m.planes = planes;
        buf.length   = dev->nplanes;

        if (0 != xioctl(fd, VIDIOC_QBUF, &buf))
        {
            perror("VIDIOC_QBUF");
            return -1;
        }
    }
    printf("queue buffers ok\n");
    return 0;
}

int v4l2_stream_on(V4l2Dev *dev)
{
    int fd = dev->fd;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (0 != xioctl(fd, VIDIOC_STREAMON, &type))
    {
        perror("VIDIOC_STREAMON");
        return -1;
    }
    printf("start capture ok\n");
    return 0;
}

int v4l2_stream_off(V4l2Dev *dev)
{
    int fd = dev->fd;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (0 != xioctl(fd, VIDIOC_STREAMOFF, &type))
    {
        perror("VIDIOC_STREAMOFF");
        return -1;
    }
    printf("stop capture ok\n");
    return 0;
}

/* 释放：先解除映射，再关闭导出的 dmabuf fd */
void v4l2_free_bufs(V4l2Dev *dev)
{
    for (int i = 0; i < dev->buf_cnt; i++)
    {
        for (unsigned int p = 0; p < dev->nplanes; p++)
        {
            if (dev->bufs[i][p])
            {
                munmap(dev->bufs[i][p], dev->buf_len[i][p]);
                dev->bufs[i][p] = NULL;
            }
            if (dev->dmabuf_fd[i][p] > 0)
            {
                close(dev->dmabuf_fd[i][p]);
                dev->dmabuf_fd[i][p] = -1;
            }
        }
    }
    dev->buf_cnt = 0;
}

void v4l2_dev_close(V4l2Dev *dev)
{
    if (dev->fd >= 0)
    {
        close(dev->fd);
        dev->fd = -1;
    }
}


//---------------------------------------------------

int v4l2_init(struct VideoDevice *self, const char *dev_name,int w, int h, uint32_t pixfmt)
{
    int ret;
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;


    ret = v4l2_dev_open(p_dev, dev_name);
    if (ret < 0)
        return -1;

    p_dev->timeout_count = 0;

    /* 始终 mmap：RGA 失败时 CPU 兜底需要源帧地址；不影响 dmabuf 零拷贝。
     * CAM_SAVE=1 只控制是否额外落 yuv 调试文件。 */
    p_dev->map_frames = 1;
    {
        const char *e = getenv("CAM_SAVE");
        p_dev->save_frames = e ? atoi(e) : 0;
    }
    p_dev->frame_cnt = 0;

    ret = v4l2_set_fmt(p_dev, w, h, pixfmt);
    if (ret < 0)
        goto err_close;

    ret = v4l2_req_export_bufs(p_dev);
    if (ret < 0)
        goto err_close;

    ret = v4l2_queue_all_bufs(p_dev);
    if (ret < 0)
        goto err_bufs;

    return 0;

err_bufs:
    v4l2_free_bufs(p_dev);
err_close:
    v4l2_dev_close(p_dev);
    return -1;
}
void v4l2_enum(struct VideoDevice *self)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    v4l2_enum_formats(p_dev);
}

/* 等一帧可读，最多 timeout_ms；成功返回 0 */
static int v4l2_wait_frame(V4l2Dev *dev, int timeout_ms)
{
    int waited = 0;

    while (waited < timeout_ms)
    {
        struct pollfd fds[1];
        int ret;

        memset(fds, 0, sizeof(fds));
        fds[0].fd = dev->fd;
        fds[0].events = POLLIN;

        ret = poll(fds, 1, 100);
        if (ret > 0)
            return 0;
        if (ret < 0 && errno != EINTR)
            return -1;

        waited += 100;
    }
    return -1;
}

/*
 * 采集假死恢复：
 *   连续 3 秒没有帧 -> STREAMOFF -> 等 300ms -> 重新 QBUF -> STREAMON
 *   2 秒内仍无帧 -> 返回 -1，由 main 退出，交给看门狗重启整个进程
 *
 * 注意：这里不 close/reopen，因为重新 REQBUFS 会换 dmabuf fd，
 *       MPP 已经 import 了旧 fd，必须由进程重启来整体重建。
 */
static int v4l2_recover(V4l2Dev *dev)
{
    metrics_v4l2_timeout();
    fprintf(stderr, "capture: no frame for %d ms, recovering...\n",
            CAPTURE_TIMEOUT_MS);

    if (v4l2_stream_off(dev) < 0)
        fprintf(stderr, "capture: STREAMOFF failed, still try restart\n");

    /* 给驱动时间把 s_stream 真正停掉，避免 STREAMON 抢跑 */
    usleep(300 * 1000);

    if (v4l2_queue_all_bufs(dev) < 0)
    {
        fprintf(stderr, "capture: re-queue buffers failed\n");
        return -1;
    }

    if (v4l2_stream_on(dev) < 0)
    {
        fprintf(stderr, "capture: STREAMON failed\n");
        return -1;
    }

    if (v4l2_wait_frame(dev, CAPTURE_RECOVER_WAIT_MS) < 0)
    {
        fprintf(stderr, "capture: still no frame after restart\n");
        return -1;
    }

    fprintf(stderr, "capture: recovered\n");
    return 0;
}

int v4l2_capture(struct VideoDevice *self, VideoFrame *frame)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    struct pollfd fds[1];
    struct v4l2_buffer buf;
    struct v4l2_plane planes[VIDEO_MAX_PLANES];
    int fd = p_dev->fd;
    int ret;

    if (!frame)
        return -1;

    memset(&buf, 0, sizeof(buf));
    memset(planes, 0, sizeof(planes));
    memset(fds, 0, sizeof(fds));
    fds[0].fd = fd;
    fds[0].events = POLLIN;

    ret = poll(fds, 1, 100);
    if (ret == 0 ||
        (ret > 0 && (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))))
    {
        p_dev->timeout_count++;
        if (p_dev->timeout_count >= CAPTURE_TIMEOUT_POLLS)
        {
            p_dev->timeout_count = 0;

            if (v4l2_recover(p_dev) < 0)
            {
                fprintf(stderr, "capture: recovery failed, fatal\n");
                return -1;
            }
            /* 恢复后帧已可读，继续走 DQBUF */
        }
        else
        {
            return 0;                   /* 100ms 内没有帧，属于正常 */
        }
    }
    else if (ret < 0)
    {
        if (errno == EINTR)
            return 0;
        perror("poll");
        return -1;
    }
    else
    {
        p_dev->timeout_count = 0;
    }

    buf.type     = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    buf.memory   = V4L2_MEMORY_MMAP;
    buf.m.planes = planes;
    buf.length   = p_dev->nplanes;

    if (0 != xioctl(fd, VIDIOC_DQBUF, &buf))
    {
        perror("VIDIOC_DQBUF");
        return -1;
    }

    /* 只填充通用帧描述，不在这里编解码，也不立刻 QBUF */
    frame->fd         = p_dev->dmabuf_fd[buf.index][0];
    frame->size       = p_dev->buf_len[buf.index][0];
    frame->index      = buf.index;
    frame->width      = p_dev->width;
    frame->height     = p_dev->height;
    frame->hor_stride = p_dev->hor_stride;
    frame->ver_stride = p_dev->ver_stride;
    frame->format     = VIDEO_FORMAT_NV12;
    frame->pts        = p_dev->frame_cnt++;
    frame->frame_id   = 0;      /* 由 pipeline 统一编号 */
    frame->pts_us     = 0;
    frame->data       = p_dev->bufs[buf.index][0]
                      ? (unsigned char *)p_dev->bufs[buf.index][0]
                        + planes[0].data_offset
                      : NULL;

    /* 可选：调试存 yuv（CAM_SAVE=1），不影响编码 */
    if (p_dev->save_frames && p_dev->bufs[buf.index][0])
    {
        char filename[64];
        snprintf(filename, sizeof(filename), "video_dma_%04d.yuv",
                 (int)frame->pts);
        int fd_file = open(filename, O_RDWR | O_CREAT | O_TRUNC, 0666);
        if (fd_file >= 0)
        {
            unsigned char *start = (unsigned char *)p_dev->bufs[buf.index][0]
                                    + planes[0].data_offset;
            if (write(fd_file, start, planes[0].bytesused) < 0)
                perror("write");
            close(fd_file);
        }
    }

    return 1;   /* 有一帧；buffer 仍由调用方持有，用完必须 release */
}

int v4l2_release(struct VideoDevice *self, const VideoFrame *frame)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    struct v4l2_buffer buf;
    struct v4l2_plane planes[VIDEO_MAX_PLANES];

    if (!frame)
        return -1;

    memset(&buf, 0, sizeof(buf));
    memset(planes, 0, sizeof(planes));
    buf.index    = frame->index;
    buf.type     = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    buf.memory   = V4L2_MEMORY_MMAP;
    buf.m.planes = planes;
    buf.length   = p_dev->nplanes;

    if (0 != xioctl(p_dev->fd, VIDIOC_QBUF, &buf))
    {
        perror("VIDIOC_QBUF");
        return -1;
    }
    return 0;
}

int v4l2_start(struct VideoDevice *self)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    int ret;
    ret = v4l2_stream_on(p_dev);
    if (ret < 0) return -1;
    else
        return 0;

}

int v4l2_stop(struct VideoDevice *self)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    int ret;
    ret = v4l2_stream_off(p_dev);
    if (ret < 0) return -1;
    else
        return 0;
}

void v4l2_close(struct VideoDevice *self)
{
    V4l2Dev *p_dev = (V4l2Dev *)self->p_priv;
    v4l2_free_bufs(p_dev);
    v4l2_dev_close(p_dev);
}


static V4l2Dev priv; 

VideoDevice v4l2_capture_dev = {
    .name = "csi_camera",
    .p_priv = &priv,
    .init = v4l2_init,
    .to_enum = v4l2_enum,
    .start = v4l2_start,
    .capture = v4l2_capture,
    .release = v4l2_release,
    .stop = v4l2_stop,
    .close = v4l2_close,
};