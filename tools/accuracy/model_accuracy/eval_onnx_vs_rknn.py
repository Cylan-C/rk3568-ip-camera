#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
11_accuracy_test / model_accuracy

对比 ONNX FP32 与 RKNN Toolkit2 量化后模型（w8a8）在测试图片上的结果。

分层理解：
  1. 物理模型精度：ONNX FP32 输出 vs RKNN 量化输出；
  2. 检测一致性：ONNX 框 vs RKNN 框（IoU 0.5）；
  3. 绝对精度：如果提供 YOLO 标注，再分别计算 ONNX/RKNN 的 TP/FP/FN、
     Precision/Recall/F1。

注意：
  - 使用 RKNN Toolkit2 重新 build 一个量化模型，然后使用 simulator 推理；
    不能直接用 load_rknn() 在 PC simulator 上推理。
  - build 的 mean/std、量化参数与 5_rga_yolo/convert_yolov8_rga.py 保持一致。
  - 当前板端检测器只使用 class 0（person）的分数，因此本工具也按 person 评估。
"""

import argparse
import csv
import glob
import json
import math
import os
import sys
import time

import numpy as np
import cv2
import onnxruntime as ort
from rknn.api import RKNN

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
IMG_SIZE = 640
CONF = 0.35
NMS = 0.45
MATCH_IOU = 0.5
PAD_COLOR = 114


def list_images(path):
    exts = ("*.jpg", "*.jpeg", "*.png", "*.bmp")
    out = []
    for e in exts:
        out.extend(glob.glob(os.path.join(path, "**", e), recursive=True))
    return sorted(set(out))


def letterbox(path):
    bgr = cv2.imread(path)
    if bgr is None:
        raise RuntimeError("cannot read image: " + path)
    rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
    oh, ow = rgb.shape[:2]
    scale = min(IMG_SIZE / ow, IMG_SIZE / oh)
    nw = max(1, int(round(ow * scale)))
    nh = max(1, int(round(oh * scale)))
    pad_x = (IMG_SIZE - nw) // 2
    pad_y = (IMG_SIZE - nh) // 2

    resized = cv2.resize(rgb, (nw, nh), interpolation=cv2.INTER_LINEAR)
    canvas = np.full((IMG_SIZE, IMG_SIZE, 3), PAD_COLOR, dtype=np.uint8)
    canvas[pad_y:pad_y + nh, pad_x:pad_x + nw] = resized
    return canvas, (ow, oh, scale, pad_x, pad_y)


def softmax(x, axis):
    x = x - np.max(x, axis=axis, keepdims=True)
    e = np.exp(x)
    return e / np.sum(e, axis=axis, keepdims=True)


def decode_outputs(raw_outputs, orig, conf=CONF, nms=NMS):
    """YOLOv8 9 输出解码；只取 class 0 (person) 分数。"""
    outs = [np.asarray(x) for x in raw_outputs]
    # batch 维去掉
    outs = [o[0] if o.ndim == 4 and o.shape[0] == 1 else o for o in outs]

    boxes_by_shape = {}
    cls_by_shape = {}
    for o in outs:
        if o.ndim != 3:
            continue
        if o.shape[0] == 64:
            boxes_by_shape[o.shape[1:]] = o
        elif o.shape[0] == 80:
            cls_by_shape[o.shape[1:]] = o

    cands = []
    for (h, w), box in boxes_by_shape.items():
        cls = cls_by_shape.get((h, w))
        if cls is None:
            continue

        stride = IMG_SIZE // w
        scores = cls[0]  # class 0: person
        mask = scores >= conf
        if not np.any(mask):
            continue

        ys, xs = np.nonzero(mask)
        b = box.reshape(4, 16, h, w)
        b = softmax(b, axis=1)  # DFL 16 classes
        dist = np.sum(b * np.arange(16, dtype=np.float32)[None, :, None, None],
                      axis=1)

        d_sel = dist[:, ys, xs]  # 4 x N
        cx = (xs.astype(np.float32) + 0.5) * stride
        cy = (ys.astype(np.float32) + 0.5) * stride
        x1 = cx - d_sel[0] * stride
        y1 = cy - d_sel[1] * stride
        x2 = cx + d_sel[2] * stride
        y2 = cy + d_sel[3] * stride
        sc = scores[ys, xs]

        for i in range(len(sc)):
            cands.append([float(x1[i]), float(y1[i]),
                          float(x2[i]), float(y2[i]), float(sc[i])])

    if not cands:
        return []

    ow, oh, scale, pad_x, pad_y = orig
    # 先做输入分辨率 NMS
    cands.sort(key=lambda x: x[4], reverse=True)
    kept = []
    for b in cands:
        keep = True
        for k in kept:
            if iou_xyxy(b, k) > nms:
                keep = False
                break
        if keep:
            kept.append(b)

    # 映射回源图坐标
    result = []
    for x1, y1, x2, y2, s in kept:
        rx1 = (x1 - pad_x) / scale
        ry1 = (y1 - pad_y) / scale
        rx2 = (x2 - pad_x) / scale
        ry2 = (y2 - pad_y) / scale
        rx1 = max(0.0, min(ow - 1.0, rx1))
        ry1 = max(0.0, min(oh - 1.0, ry1))
        rx2 = max(0.0, min(ow - 1.0, rx2))
        ry2 = max(0.0, min(oh - 1.0, ry2))
        if rx2 > rx1 and ry2 > ry1:
            result.append([rx1, ry1, rx2, ry2, s])
    return result


def iou_xyxy(a, b):
    x1 = max(a[0], b[0]); y1 = max(a[1], b[1])
    x2 = min(a[2], b[2]); y2 = min(a[3], b[3])
    iw = max(0.0, x2 - x1); ih = max(0.0, y2 - y1)
    inter = iw * ih
    if inter <= 0:
        return 0.0
    aa = max(0.0, a[2] - a[0]) * max(0.0, a[3] - a[1])
    ab = max(0.0, b[2] - b[0]) * max(0.0, b[3] - b[1])
    return inter / (aa + ab - inter + 1e-9)


def match_to_reference(ref, pred, thr=MATCH_IOU):
    """以 ref 为参考，贪心匹配 pred；返回匹配对/未匹配 pred/未匹配 ref。"""
    ref_used = [False] * len(ref)
    pred_used = [False] * len(pred)
    pairs = []
    # 按 pred 置信度从高到低
    order = sorted(range(len(pred)), key=lambda i: pred[i][4], reverse=True)
    for pi in order:
        best = -1
        best_iou = thr
        for ri in range(len(ref)):
            if ref_used[ri]:
                continue
            v = iou_xyxy(ref[ri], pred[pi])
            if v >= best_iou:
                best = ri
                best_iou = v
        if best >= 0:
            ref_used[best] = True
            pred_used[pi] = True
            pairs.append((best, pi, best_iou))
    return pairs, [i for i, u in enumerate(pred_used) if not u], \
           [i for i, u in enumerate(ref_used) if not u]


def load_yolo_labels(path, ow, oh):
    """读取 YOLO 标注，只保留 class 0，转换为像素 xyxy。"""
    boxes = []
    if not path or not os.path.exists(path):
        return boxes
    with open(path, "r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            t = line.strip().split()
            if len(t) < 5:
                continue
            try:
                cls = int(float(t[0]))
                cx, cy, w, h = [float(x) for x in t[1:5]]
            except ValueError:
                continue
            if cls != 0:
                continue
            x1 = (cx - w / 2.0) * ow
            y1 = (cy - h / 2.0) * oh
            x2 = (cx + w / 2.0) * ow
            y2 = (cy + h / 2.0) * oh
            boxes.append([x1, y1, x2, y2, 1.0])
    return boxes


def detect_scores(onnx_out, rknn_out):
    """原始 9 个输出逐张量比较。"""
    oo = [np.asarray(x).astype(np.float32) for x in onnx_out]
    rr = [np.asarray(x).astype(np.float32) for x in rknn_out]

    def key(a):
        return tuple(a.shape)

    om = {key(a): a for a in oo}
    rm = {key(a): a for a in rr}
    common = sorted(set(om) & set(rm), key=lambda k: (len(k), k))
    if not common:
        return {"mean_cosine": None, "mean_mae": None, "mean_max_abs": None}

    cosines, maes, maxs = [], [], []
    for k in common:
        a = om[k].ravel().astype(np.float64)
        b = rm[k].ravel().astype(np.float64)
        na = np.linalg.norm(a); nb = np.linalg.norm(b)
        cos = float(np.dot(a, b) / (na * nb + 1e-12))
        cosines.append(cos)
        maes.append(float(np.mean(np.abs(a - b))))
        maxs.append(float(np.max(np.abs(a - b))))
    return {
        "mean_cosine": float(np.mean(cosines)),
        "mean_mae": float(np.mean(maes)),
        "mean_max_abs": float(np.max(maxs)),
        "tensors": len(common),
    }


def make_rknn(onnx_path, calib_dir, calib_limit=0, work_dir="."):
    images = list_images(calib_dir)
    if not images:
        raise RuntimeError("no calibration images: %s" % calib_dir)
    if calib_limit > 0:
        images = images[:calib_limit]
    calib_txt = os.path.join(work_dir, ".calib_list.txt")
    with open(calib_txt, "w", encoding="utf-8") as f:
        for p in images:
            f.write(os.path.abspath(p) + "\n")

    rknn = RKNN(verbose=False)
    ret = rknn.config(
        mean_values=[[0, 0, 0]],
        std_values=[[255, 255, 255]],
        target_platform="rk3568",
        quantized_dtype="w8a8",
        quantized_algorithm="normal",
        quantized_method="channel",
        optimization_level=3,
        quant_img_RGB2BGR=False,
    )
    if ret != 0:
        raise RuntimeError("rknn.config ret=%d" % ret)
    ret = rknn.load_onnx(model=onnx_path)
    if ret != 0:
        raise RuntimeError("load_onnx ret=%d" % ret)
    print("build quantized model with %d calib images..." % len(images))
    ret = rknn.build(do_quantization=True, dataset=calib_txt)
    if ret != 0:
        raise RuntimeError("rknn.build ret=%d" % ret)
    ret = rknn.init_runtime()
    if ret != 0:
        raise RuntimeError("init_runtime ret=%d" % ret)
    return rknn


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--onnx", default=os.path.join(REPO_ROOT, "models", "yolov8n.onnx"))
    ap.add_argument("--calib-dir", default=os.path.join(REPO_ROOT, "tools", "model_convert", "calib_sample"))
    ap.add_argument("--test-dir", required=False, default="./test_images")
    ap.add_argument("--labels-dir", default="")
    ap.add_argument("--out", default="./results/model_accuracy")
    ap.add_argument("--max-images", type=int, default=0)
    ap.add_argument("--calib-limit", type=int, default=0)
    ap.add_argument("--export-rknn", default="")
    args = ap.parse_args()

    imgs = list_images(args.test_dir)
    if not imgs:
        print("no test images in", args.test_dir)
        sys.exit(2)
    if args.max_images > 0:
        imgs = imgs[:args.max_images]

    os.makedirs(args.out, exist_ok=True)
    pred_onnx_dir = os.path.join(args.out, "preds_onnx")
    pred_rknn_dir = os.path.join(args.out, "preds_rknn")
    os.makedirs(pred_onnx_dir, exist_ok=True)
    os.makedirs(pred_rknn_dir, exist_ok=True)

    print("test images:", len(imgs))
    print("onnx:", args.onnx)

    sess = ort.InferenceSession(args.onnx, providers=["CPUExecutionProvider"])
    in_name = sess.get_inputs()[0].name

    rknn = make_rknn(args.onnx, args.calib_dir, args.calib_limit, args.out)
    if args.export_rknn:
        rknn.export_rknn(args.export_rknn)
        print("exported:", args.export_rknn)

    rows = []
    out_diffs = []
    agreement = []
    counts = {"onnx": {"tp": 0, "fp": 0, "fn": 0},
              "rknn": {"tp": 0, "fp": 0, "fn": 0}}
    has_labels = bool(args.labels_dir)

    try:
        for idx, path in enumerate(imgs, 1):
            stem = os.path.splitext(os.path.basename(path))[0]
            arr, orig = letterbox(path)

            onx = arr.astype(np.float32).transpose(2, 0, 1)[None] / 255.0
            onnx_out = sess.run(None, {in_name: onx})

            rknn_out = rknn.inference(inputs=[arr[None].astype(np.uint8)],
                                      data_format=["nhwc"])
            if rknn_out is None:
                raise RuntimeError("rknn inference failed: " + path)

            onnx_boxes = decode_outputs(onnx_out, orig)
            rknn_boxes = decode_outputs(rknn_out, orig)

            diff = detect_scores(onnx_out, rknn_out)
            out_diffs.append(diff)

            pairs, only_pred, only_ref = match_to_reference(onnx_boxes, rknn_boxes)
            common = len(pairs)
            denom = len(onnx_boxes) + len(rknn_boxes)
            det_f1 = (2.0 * common / denom) if denom else 1.0
            mean_iou = float(np.mean([p[2] for p in pairs])) if pairs else 0.0
            score_diff = (float(np.mean([abs(onnx_boxes[p[0]][4] - rknn_boxes[p[1]][4])
                                         for p in pairs])) if pairs else 0.0)
            agreement.append({"f1": det_f1, "mean_iou": mean_iou})

            row = {
                "image": os.path.basename(path),
                "onnx_boxes": len(onnx_boxes),
                "rknn_boxes": len(rknn_boxes),
                "matched": common,
                "onnx_only": len(only_ref),
                "rknn_only": len(only_pred),
                "det_f1": det_f1,
                "match_iou": mean_iou,
                "score_diff": score_diff,
                "tensor_cosine": diff.get("mean_cosine"),
                "tensor_mae": diff.get("mean_mae"),
                "tensor_max_abs": diff.get("mean_max_abs"),
            }

            # 保存预测框（每次覆盖同名文件，避免重复累积）
            with open(os.path.join(pred_onnx_dir, stem + ".txt"), "w") as f:
                for box in onnx_boxes:
                    f.write("%.6f %.6f %.6f %.6f %.6f\n" % tuple(box))
            with open(os.path.join(pred_rknn_dir, stem + ".txt"), "w") as f:
                for box in rknn_boxes:
                    f.write("%.6f %.6f %.6f %.6f %.6f\n" % tuple(box))

            if has_labels:
                ow, oh = orig[0], orig[1]
                gt_path = os.path.join(args.labels_dir, stem + ".txt")
                gt = load_yolo_labels(gt_path, ow, oh)
                for name, preds in (("onnx", onnx_boxes), ("rknn", rknn_boxes)):
                    pairs_g, only_p, only_r = match_to_reference(gt, preds)
                    tp = len(pairs_g); fp = len(only_p); fn = len(only_r)
                    counts[name]["tp"] += tp
                    counts[name]["fp"] += fp
                    counts[name]["fn"] += fn
                    row[name + "_tp"] = tp
                    row[name + "_fp"] = fp
                    row[name + "_fn"] = fn

            rows.append(row)
            if idx % 10 == 0 or idx == len(imgs):
                print("[%d/%d] %s onnx=%d rknn=%d matched=%d" %
                      (idx, len(imgs), os.path.basename(path),
                       len(onnx_boxes), len(rknn_boxes), common))
    finally:
        rknn.release()

    # 写 CSV
    csv_path = os.path.join(args.out, "per_image.csv")
    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    def avg_field(k, rr):
        v = [r[k] for r in rr if r.get(k) is not None]
        return float(np.mean(v)) if v else None

    summary = {
        "conf": CONF, "nms": NMS, "match_iou": MATCH_IOU,
        "n_images": len(imgs),
        "raw_output_diff": {
            "mean_cosine": avg_field("tensor_cosine", rows),
            "mean_mae": avg_field("tensor_mae", rows),
            "mean_max_abs": avg_field("tensor_max_abs", rows),
        },
        "detection_agreement": {
            "mean_det_f1": avg_field("det_f1", rows),
            "mean_match_iou": avg_field("match_iou", rows),
            "mean_score_diff": avg_field("score_diff", rows),
        },
    }
    if has_labels:
        summary["absolute"] = {}
        for name in ("onnx", "rknn"):
            tp = counts[name]["tp"]; fp = counts[name]["fp"]; fn = counts[name]["fn"]
            p = tp / (tp + fp) if tp + fp else 0.0
            r = tp / (tp + fn) if tp + fn else 0.0
            f1 = 2 * p * r / (p + r) if p + r else 0.0
            summary["absolute"][name] = {"tp": tp, "fp": fp, "fn": fn,
                                         "precision": p, "recall": r, "f1": f1}

    with open(os.path.join(args.out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    print("\nsummary:")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    print("results:", args.out)


if __name__ == "__main__":
    main()
