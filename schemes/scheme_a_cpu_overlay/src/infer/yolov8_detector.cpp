#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <new>
#include <string>
#include <vector>

#include "rknn_api.h"
#include "infer_manager.h"
#include "yolov8_detector.h"

namespace {

constexpr int kOutputs = 9;
constexpr int kMaxCandidates = 8400;
constexpr int kAlign = 8;

class Yolov8Detector {
public:
    Yolov8Detector() = default;
    ~Yolov8Detector() { release(); }

    Yolov8Detector(const Yolov8Detector &) = delete;
    Yolov8Detector &operator=(const Yolov8Detector &) = delete;

    bool init(const std::string &model_path, float conf, float nms,
              std::string &err) {
        release();
        conf_ = conf > 0 ? conf : 0.35f;
        nms_ = nms > 0 ? nms : 0.45f;

        if (!readFile(model_path, model_, err))
            return false;

        int ret = rknn_init(&ctx_, model_.data(),
                            static_cast<uint32_t>(model_.size()), 0, nullptr);
        if (ret != RKNN_SUCC) {
            err = "rknn_init failed: " + std::to_string(ret);
            release();
            return false;
        }

        rknn_input_output_num io{};
        ret = rknn_query(ctx_, RKNN_QUERY_IN_OUT_NUM, &io, sizeof(io));
        if (ret != RKNN_SUCC) {
            err = "query io_num failed: " + std::to_string(ret);
            release();
            return false;
        }
        if (io.n_input != 1 || io.n_output != kOutputs) {
            err = "expect 1 input / 9 outputs, got " +
                  std::to_string(io.n_input) + "/" + std::to_string(io.n_output);
            release();
            return false;
        }
        out_count_ = static_cast<int>(io.n_output);

        std::memset(&in_attr_, 0, sizeof(in_attr_));
        in_attr_.index = 0;
        ret = rknn_query(ctx_, RKNN_QUERY_INPUT_ATTR, &in_attr_, sizeof(in_attr_));
        if (ret != RKNN_SUCC) {
            err = "query input attr failed: " + std::to_string(ret);
            release();
            return false;
        }
        dumpAttr("input", in_attr_);

        // ONNX/RKNN 的输入通常是 NCHW；RGA 写的是 packed RGB888。
        // 按官方 rknn_create_mem_with_rga_demo 的做法：
        //   查询时按模型布局取 H/W；
        //   创建 io_mem 时把 attr.fmt 改成 NHWC、type 改成 UINT8。
        if (in_attr_.n_dims != 4) {
            err = "expect 4-D input";
            release();
            return false;
        }
        if (in_attr_.dims[3] == 3) {
            in_h_ = static_cast<int>(in_attr_.dims[1]);
            in_w_ = static_cast<int>(in_attr_.dims[2]);
        } else if (in_attr_.dims[1] == 3) {
            in_h_ = static_cast<int>(in_attr_.dims[2]);
            in_w_ = static_cast<int>(in_attr_.dims[3]);
        } else {
            err = "unexpected model input shape";
            release();
            return false;
        }
        stride_ = alignUp(in_w_, kAlign);

        // 官方零拷贝模式：UINT8 + NHWC，RGA 写 RGB888。
        in_attr_.type = RKNN_TENSOR_UINT8;
        in_attr_.fmt = RKNN_TENSOR_NHWC;
        in_attr_.w_stride = static_cast<uint32_t>(stride_);
        in_attr_.h_stride = static_cast<uint32_t>(in_h_);
        in_attr_.size = static_cast<uint32_t>(in_w_ * in_h_ * 3);
        in_attr_.size_with_stride = static_cast<uint32_t>(stride_ * in_h_ * 3);

        in_mem_ = rknn_create_mem(ctx_, in_attr_.size_with_stride);
        if (!in_mem_ || in_mem_->fd < 0) {
            err = "rknn_create_mem failed (no dma-buf fd)";
            release();
            return false;
        }

        // 画布只初始化一次：114 灰，RGA 每帧只覆盖中间缩放区域。
        // 不在每帧做 imfill，规避 RGA 1.3.1 对 rknn dma-buf colorfill 的兼容问题。
        if (in_mem_->virt_addr) {
            std::memset(in_mem_->virt_addr, 0x72, in_attr_.size_with_stride);
            rknn_mem_sync(ctx_, in_mem_, RKNN_MEMORY_SYNC_TO_DEVICE);
        }

        ret = rknn_set_io_mem(ctx_, in_mem_, &in_attr_);
        if (ret != RKNN_SUCC) {
            err = "rknn_set_io_mem failed: " + std::to_string(ret);
            release();
            return false;
        }

        for (int i = 0; i < out_count_; ++i) {
            std::memset(&out_attrs_[i], 0, sizeof(out_attrs_[i]));
            out_attrs_[i].index = static_cast<uint32_t>(i);
            ret = rknn_query(ctx_, RKNN_QUERY_OUTPUT_ATTR,
                             &out_attrs_[i], sizeof(out_attrs_[i]));
            if (ret != RKNN_SUCC) {
                err = "query output " + std::to_string(i) + " failed";
                release();
                return false;
            }
            dumpAttr("output", out_attrs_[i]);
        }

        std::printf("model input: NHWC %dx%d, stride=%d, fd=%d, virt=%p\n",
                    in_w_, in_h_, stride_, in_mem_->fd, in_mem_->virt_addr);
        return true;
    }

    int inputFd() const { return in_mem_ ? in_mem_->fd : -1; }
    int inputWidth() const { return in_w_; }
    int inputHeight() const { return in_h_; }
    int inputStride() const { return stride_; }
    const unsigned char *inputRgb() const {
        return in_mem_ ? static_cast<const unsigned char *>(in_mem_->virt_addr) : nullptr;
    }

    bool run(double &ms, std::string &err) {
        if (!ctx_ || !in_mem_) {
            err = "model not initialized";
            return false;
        }
        auto t0 = std::chrono::steady_clock::now();
        int ret = rknn_run(ctx_, nullptr);
        auto t1 = std::chrono::steady_clock::now();
        infer_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
        ms = infer_ms_;
        if (ret != RKNN_SUCC) {
            err = "rknn_run failed: " + std::to_string(ret);
            return false;
        }
        return true;
    }

    bool getResult(InferResult *result, std::string &err) {
        if (!ctx_ || !result) {
            err = "model not initialized";
            return false;
        }

        std::array<rknn_output, kOutputs> outputs{};
        for (int i = 0; i < out_count_; ++i) {
            outputs[i].want_float = 1;
            outputs[i].is_prealloc = 0;
        }

        int ret = rknn_outputs_get(ctx_, static_cast<uint32_t>(out_count_),
                                   outputs.data(), nullptr);
        if (ret != RKNN_SUCC) {
            err = "rknn_outputs_get failed: " + std::to_string(ret);
            return false;
        }

        decode(outputs.data(), result);
        rknn_outputs_release(ctx_, static_cast<uint32_t>(out_count_),
                             outputs.data());
        result->infer_ms = infer_ms_;
        return true;
    }

    void release() {
        if (ctx_ && in_mem_) {
            rknn_destroy_mem(ctx_, in_mem_);
            in_mem_ = nullptr;
        }
        if (ctx_) {
            rknn_destroy(ctx_);
            ctx_ = 0;
        }
        model_.clear();
        out_count_ = 0;
        in_w_ = in_h_ = stride_ = 0;
    }

private:
    static int alignUp(int v, int a) { return (v + a - 1) / a * a; }

    static bool readFile(const std::string &path,
                         std::vector<unsigned char> &data,
                         std::string &err) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs) {
            err = "open model failed: " + path;
            return false;
        }
        std::streamsize n = ifs.tellg();
        if (n <= 0) {
            err = "model size invalid";
            return false;
        }
        ifs.seekg(0, std::ios::beg);
        data.resize(static_cast<size_t>(n));
        if (!ifs.read(reinterpret_cast<char *>(data.data()), n)) {
            err = "read model failed";
            return false;
        }
        return true;
    }

    static void dumpAttr(const char *tag, const rknn_tensor_attr &a) {
        std::printf("%s: n_dims=%u dims=[", tag, a.n_dims);
        for (uint32_t i = 0; i < a.n_dims; ++i)
            std::printf("%s%u", i ? "," : "", a.dims[i]);
        std::printf("] fmt=%d type=%d size=%u stride=%u\n",
                    a.fmt, a.type, a.size, a.w_stride);
    }

    static float iou(const InferBox &a, const InferBox &b) {
        float xx1 = std::max(a.x1, b.x1);
        float yy1 = std::max(a.y1, b.y1);
        float xx2 = std::min(a.x2, b.x2);
        float yy2 = std::min(a.y2, b.y2);
        float w = xx2 - xx1;
        float h = yy2 - yy1;
        if (w <= 0 || h <= 0)
            return 0;
        float inter = w * h;
        float aa = (a.x2 - a.x1) * (a.y2 - a.y1);
        float bb = (b.x2 - b.x1) * (b.y2 - b.y1);
        return inter / (aa + bb - inter + 1e-6f);
    }

    void decode(const rknn_output *outputs, InferResult *result) {
        std::vector<InferBox> cand;
        cand.reserve(256);

        for (int bi = 0; bi < out_count_; ++bi) {
            if (out_attrs_[bi].n_dims != 4 || out_attrs_[bi].dims[1] != 64)
                continue;

            const int H = static_cast<int>(out_attrs_[bi].dims[2]);
            const int W = static_cast<int>(out_attrs_[bi].dims[3]);
            int ci = -1;

            for (int j = 0; j < out_count_; ++j) {
                if (out_attrs_[j].n_dims == 4 &&
                    out_attrs_[j].dims[1] == 80 &&
                    out_attrs_[j].dims[2] == static_cast<uint32_t>(H) &&
                    out_attrs_[j].dims[3] == static_cast<uint32_t>(W)) {
                    ci = j;
                    break;
                }
            }
            if (ci < 0)
                continue;

            const int stride = in_w_ / W;
            const float *box = static_cast<const float *>(outputs[bi].buf);
            const float *cls = static_cast<const float *>(outputs[ci].buf);

            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    float score = cls[static_cast<size_t>(y) * W + x];
                    if (score < conf_)
                        continue;

                    float d[4];
                    for (int side = 0; side < 4; ++side) {
                        const float *v = box +
                            static_cast<size_t>(side * 16) * H * W +
                            static_cast<size_t>(y) * W + x;
                        float maxv = -1e30f;
                        float sum = 0.0f;
                        float acc = 0.0f;

                        for (int k = 0; k < 16; ++k) {
                            float vv = v[static_cast<size_t>(k) * H * W];
                            if (vv > maxv) maxv = vv;
                        }
                        for (int k = 0; k < 16; ++k) {
                            float e = std::exp(v[static_cast<size_t>(k) * H * W] - maxv);
                            sum += e;
                            acc += static_cast<float>(k) * e;
                        }
                        d[side] = acc / (sum + 1e-9f);
                    }

                    float cx = (static_cast<float>(x) + 0.5f) * stride;
                    float cy = (static_cast<float>(y) + 0.5f) * stride;
                    float x1 = cx - d[0] * stride;
                    float y1 = cy - d[1] * stride;
                    float x2 = cx + d[2] * stride;
                    float y2 = cy + d[3] * stride;

                    if (x1 < 0) x1 = 0;
                    if (y1 < 0) y1 = 0;
                    if (x2 > in_w_ - 1) x2 = in_w_ - 1;
                    if (y2 > in_h_ - 1) y2 = in_h_ - 1;
                    if (x2 <= x1 || y2 <= y1)
                        continue;

                    InferBox b;
                    b.x1 = x1;
                    b.y1 = y1;
                    b.x2 = x2;
                    b.y2 = y2;
                    b.score = score;
                    cand.push_back(b);
                }
            }
        }

        std::sort(cand.begin(), cand.end(),
                  [](const InferBox &a, const InferBox &b) {
                      return a.score > b.score;
                  });

        result->count = 0;
        for (const auto &b : cand) {
            if (result->count >= INFER_MAX_DETECTIONS)
                break;
            bool ok = true;
            for (int i = 0; i < result->count; ++i) {
                if (iou(b, result->boxes[i]) > nms_) {
                    ok = false;
                    break;
                }
            }
            if (ok)
                result->boxes[result->count++] = b;
        }
    }

    rknn_context ctx_ = 0;
    std::vector<unsigned char> model_;
    rknn_tensor_attr in_attr_{};
    std::array<rknn_tensor_attr, kOutputs> out_attrs_{};
    int out_count_ = 0;
    int in_w_ = 0;
    int in_h_ = 0;
    int stride_ = 0;
    rknn_tensor_mem *in_mem_ = nullptr;
    float conf_ = 0.35f;
    float nms_ = 0.45f;
    double infer_ms_ = 0.0;
};

}  // namespace

struct Yolov8Handle {
    Yolov8Detector impl;
};

extern "C" {

Yolov8Handle *yolov8_create(void)
{
    return new (std::nothrow) Yolov8Handle();
}

int yolov8_init(Yolov8Handle *h, const char *model_path,
                float conf_thresh, float nms_thresh)
{
    if (!h || !model_path)
        return -1;
    std::string err;
    if (!h->impl.init(model_path, conf_thresh, nms_thresh, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return -1;
    }
    return 0;
}

int yolov8_input_fd(Yolov8Handle *h) { return h ? h->impl.inputFd() : -1; }
int yolov8_input_width(Yolov8Handle *h) { return h ? h->impl.inputWidth() : 0; }
int yolov8_input_height(Yolov8Handle *h) { return h ? h->impl.inputHeight() : 0; }
int yolov8_input_stride(Yolov8Handle *h) { return h ? h->impl.inputStride() : 0; }
const unsigned char *yolov8_input_rgb(Yolov8Handle *h) {
    return h ? h->impl.inputRgb() : nullptr;
}

int yolov8_run(Yolov8Handle *h)
{
    if (!h)
        return -1;
    double ms = 0;
    std::string err;
    if (!h->impl.run(ms, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return -1;
    }
    return 0;
}

int yolov8_get_result(Yolov8Handle *h, InferResult *result)
{
    if (!h || !result)
        return -1;
    std::string err;
    if (!h->impl.getResult(result, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return -1;
    }
    return 0;
}

void yolov8_destroy(Yolov8Handle *h)
{
    delete h;
}

static int infer_init(InferDevice *self, const char *model_path,
                      float conf, float nms)
{
    if (!self)
        return -1;
    if (self->priv)
        return 0;
    Yolov8Handle *h = yolov8_create();
    if (!h)
        return -1;
    if (yolov8_init(h, model_path, conf, nms) != 0) {
        yolov8_destroy(h);
        return -1;
    }
    self->priv = h;
    return 0;
}

static int infer_input_fd(InferDevice *self) {
    return self && self->priv ? yolov8_input_fd((Yolov8Handle *)self->priv) : -1;
}
static int infer_input_width(InferDevice *self) {
    return self && self->priv ? yolov8_input_width((Yolov8Handle *)self->priv) : 0;
}
static int infer_input_height(InferDevice *self) {
    return self && self->priv ? yolov8_input_height((Yolov8Handle *)self->priv) : 0;
}
static int infer_input_stride(InferDevice *self) {
    return self && self->priv ? yolov8_input_stride((Yolov8Handle *)self->priv) : 0;
}
static const unsigned char *infer_input_rgb(InferDevice *self) {
    return self && self->priv ? yolov8_input_rgb((Yolov8Handle *)self->priv) : nullptr;
}
static int infer_run(InferDevice *self) {
    return self && self->priv ? yolov8_run((Yolov8Handle *)self->priv) : -1;
}
static int infer_get_result(InferDevice *self, InferResult *result) {
    return self && self->priv ? yolov8_get_result((Yolov8Handle *)self->priv, result) : -1;
}
static void infer_destroy(InferDevice *self) {
    if (self && self->priv) {
        yolov8_destroy((Yolov8Handle *)self->priv);
        self->priv = nullptr;
    }
}

static const InferOps g_yolov8_ops = {
    infer_init,
    infer_input_fd,
    infer_input_width,
    infer_input_height,
    infer_input_stride,
    infer_input_rgb,
    infer_run,
    infer_get_result,
    infer_destroy,
};

InferDevice yolov8_infer_dev = {
    "yolov8",
    &g_yolov8_ops,
    nullptr,
    nullptr,
};

}  // extern "C"
