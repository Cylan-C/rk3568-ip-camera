#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把 YOLOv8n ONNX 转成 RKNN，供 RGA + RKNN 零拷贝输入使用。

重要说明：
  RKNN Toolkit2 2.3.2 的 mean_values 按 ONNX 的 NCHW 输入解析，
  直接喂 [1,640,640,3] 的 NHWC ONNX 会报：
      "The len of mean_values ... expect 640"

  官方 rknn_create_mem_with_rga_demo 的做法是：
      模型仍按 NCHW 转换；
      运行时 rknn_tensor_attr.fmt = RKNN_TENSOR_NHWC，
      type = RKNN_TENSOR_UINT8，
      rknn_create_mem + RGA 写 RGB888 + rknn_set_io_mem。

  所以这里不再对 ONNX 插 Transpose，只做：
      ONNX(NCHW) -> RKNN
  运行时由 C++ detector 设置 NHWC 输入属性。

用法：
  python3 convert_yolov8_rga.py \
      --onnx yolov8n.onnx \
      --out yolov8n_rga.rknn \
      --calib-dir calib

校准集：
  calib/ 下放 200~500 张 jpg/png，不需要标注。
  没有 calib/ 时退回 bus.jpg，仅用于验证转换流程，量化精度不保证。
"""

import argparse
import glob
import os
import shutil
import sys
import tempfile

import onnx

try:
    from rknn.api import RKNN
except ImportError:
    print("RKNN Toolkit2 not found. Activate the rknn263/rknn232 conda env first.")
    sys.exit(1)


def check_onnx(path, imgsz):
    model = onnx.load(path)
    graph = model.graph
    if not graph.input:
        raise RuntimeError("ONNX has no input")

    inp = graph.input[0]
    dims = [d.dim_value for d in inp.type.tensor_type.shape.dim]
    print("ONNX input:", inp.name, dims)

    if len(dims) != 4:
        raise RuntimeError("expect 4-D ONNX input")
    if dims[1] == 3 and dims[2] == imgsz and dims[3] == imgsz:
        print("  layout: NCHW, OK for RKNN conversion")
        return
    if dims[3] == 3:
        raise RuntimeError(
            "ONNX is NHWC. RKNN Toolkit2 mean_values expects NCHW; "
            "please export the original NCHW YOLOv8 ONNX.")
    raise RuntimeError("unexpected ONNX input shape: %s" % dims)


def build_calib_list(calib_dir, fallback_image, out_txt):
    images = []
    if calib_dir and os.path.isdir(calib_dir):
        for ext in ("*.jpg", "*.jpeg", "*.png", "*.bmp"):
            images.extend(glob.glob(os.path.join(calib_dir, "**", ext), recursive=True))
        images = sorted(set(images))

    if not images and fallback_image and os.path.isfile(fallback_image):
        images = [fallback_image]
        print("WARNING: no calibration images found, fallback to:", fallback_image)

    if not images:
        raise RuntimeError("no calibration images")

    with open(out_txt, "w", encoding="utf-8") as f:
        for p in images:
            f.write(os.path.abspath(p) + "\n")

    print("calibration images:", len(images))
    return len(images)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--onnx", default="yolov8n.onnx")
    ap.add_argument("--out", default="yolov8n_rga.rknn")
    ap.add_argument("--calib-dir", default="calib")
    ap.add_argument("--fallback-image", default="bus.jpg")
    ap.add_argument("--imgsz", type=int, default=640)
    ap.add_argument("--no-quant", action="store_true")
    ap.add_argument("--keep-onnx", action="store_true")
    args = ap.parse_args()

    if not os.path.isfile(args.onnx):
        print("ONNX not found:", args.onnx)
        sys.exit(2)

    check_onnx(args.onnx, args.imgsz)

    work = tempfile.mkdtemp(prefix="rknn_rga_")
    prepared_onnx = os.path.join(work, "yolov8n_for_rknn.onnx")
    calib_txt = os.path.join(work, "calib.txt")

    try:
        shutil.copy(args.onnx, prepared_onnx)
        n = build_calib_list(args.calib_dir, args.fallback_image, calib_txt)
        if n < 20:
            print("WARNING: calibration set is small (%d), accuracy may drop." % n)

        rknn = RKNN(verbose=True)
        rknn.config(
            mean_values=[[0, 0, 0]],
            std_values=[[255, 255, 255]],
            target_platform="rk3568",
            quantized_dtype="w8a8",
            quantized_algorithm="normal",
            quantized_method="channel",
            optimization_level=3,
            quant_img_RGB2BGR=False,
        )

        print("loading:", prepared_onnx)
        ret = rknn.load_onnx(model=prepared_onnx)
        if ret != 0:
            raise RuntimeError("load_onnx failed: %d" % ret)

        print("building...")
        ret = rknn.build(
            do_quantization=not args.no_quant,
            dataset=calib_txt,
        )
        if ret != 0:
            raise RuntimeError("build failed: %d" % ret)

        ret = rknn.export_rknn(args.out)
        if ret != 0:
            raise RuntimeError("export_rknn failed: %d" % ret)

        print("saved:", args.out, os.path.getsize(args.out), "bytes")
        print("NOTE: at runtime set input attr fmt=NHWC, type=UINT8;")
        print("      RGA writes RGB888, wstride = align(640, 8) = 640;")
        print("      then rknn_create_mem + rknn_set_io_mem + rknn_run.")

        rknn.release()

        if args.keep_onnx:
            shutil.copy(prepared_onnx, "yolov8n_for_rknn_keep.onnx")
            print("kept: yolov8n_for_rknn_keep.onnx")

    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
