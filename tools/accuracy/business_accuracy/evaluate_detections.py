#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
11_accuracy_test / business_accuracy

对部署后的检测结果做 person 业务准确率评估。

输入：
  images/           原始帧（jpg/png）
  labels/           YOLO 标注：0 cx cy w h（归一化；只取 class 0）
  preds/            每帧一个同名 txt：x1 y1 x2 y2 score（源图像素坐标）

输出：
  per_image.csv
  summary.json

IoU 匹配规则：
  - 预测按 score 从高到低；
  - 每个 GT 最多匹配一个预测；
  - IoU >= 阈值（默认 0.5）记为 TP；
  - 未匹配预测为 FP；
  - 未匹配 GT 为 FN。
"""

import argparse
import csv
import glob
import json
import os
import sys

import cv2
import numpy as np

MATCH_IOU = 0.5
CLASS_ID = 0


def list_images(path):
    out = []
    for e in ("*.jpg", "*.jpeg", "*.png", "*.bmp"):
        out.extend(glob.glob(os.path.join(path, "**", e), recursive=True))
    return sorted(set(out))


def iou(a, b):
    x1 = max(a[0], b[0]); y1 = max(a[1], b[1])
    x2 = min(a[2], b[2]); y2 = min(a[3], b[3])
    iw = max(0.0, x2 - x1); ih = max(0.0, y2 - y1)
    inter = iw * ih
    if inter <= 0:
        return 0.0
    aa = max(0.0, a[2] - a[0]) * max(0.0, a[3] - a[1])
    ab = max(0.0, b[2] - b[0]) * max(0.0, b[3] - b[1])
    return inter / (aa + ab - inter + 1e-9)


def read_gt(path, w, h):
    boxes = []
    if not os.path.exists(path):
        return boxes
    with open(path, encoding="utf-8", errors="ignore") as f:
        for line in f:
            t = line.strip().split()
            if len(t) < 5:
                continue
            try:
                cls = int(float(t[0]))
                cx, cy, bw, bh = [float(x) for x in t[1:5]]
            except ValueError:
                continue
            if cls != CLASS_ID:
                continue
            x1 = (cx - bw / 2.0) * w
            y1 = (cy - bh / 2.0) * h
            x2 = (cx + bw / 2.0) * w
            y2 = (cy + bh / 2.0) * h
            boxes.append([x1, y1, x2, y2, 1.0])
    return boxes


def read_pred(path, conf):
    boxes = []
    if not os.path.exists(path):
        return boxes
    with open(path, encoding="utf-8", errors="ignore") as f:
        for line in f:
            t = line.strip().split()
            if len(t) < 4:
                continue
            try:
                vals = [float(x) for x in t]
            except ValueError:
                continue
            if len(vals) >= 5:
                x1, y1, x2, y2, s = vals[:5]
            else:
                x1, y1, x2, y2 = vals[:4]
                s = 1.0
            if s < conf:
                continue
            boxes.append([x1, y1, x2, y2, s])
    return boxes


def match(gt, pred, iou_thr):
    gt_used = [False] * len(gt)
    pred_used = [False] * len(pred)
    pairs = []
    order = sorted(range(len(pred)), key=lambda i: pred[i][4], reverse=True)
    for pi in order:
        best = -1
        best_iou = iou_thr
        for gi in range(len(gt)):
            if gt_used[gi]:
                continue
            v = iou(gt[gi], pred[pi])
            if v >= best_iou:
                best = gi
                best_iou = v
        if best >= 0:
            gt_used[best] = True
            pred_used[pi] = True
            pairs.append((best, pi, best_iou))
    tp = len(pairs)
    fp = sum(1 for x in pred_used if not x)
    fn = sum(1 for x in gt_used if not x)
    return tp, fp, fn


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--images", required=True)
    ap.add_argument("--labels", required=True)
    ap.add_argument("--preds", required=True)
    ap.add_argument("--out", default="./results/business_accuracy")
    ap.add_argument("--conf", type=float, default=0.0)
    ap.add_argument("--iou", type=float, default=MATCH_IOU)
    ap.add_argument("--fps", type=float, default=10.0,
                    help="仅在图片是连续视频帧时用于估算误报/分钟；否则不要作为严格结果")
    args = ap.parse_args()

    imgs = list_images(args.images)
    if not imgs:
        print("no images:", args.images)
        sys.exit(2)
    os.makedirs(args.out, exist_ok=True)

    rows = []
    total_tp = total_fp = total_fn = 0
    for path in imgs:
        im = cv2.imread(path)
        if im is None:
            print("read fail:", path)
            continue
        h, w = im.shape[:2]
        stem = os.path.splitext(os.path.basename(path))[0]
        gt = read_gt(os.path.join(args.labels, stem + ".txt"), w, h)
        pred = read_pred(os.path.join(args.preds, stem + ".txt"), args.conf)
        tp, fp, fn = match(gt, pred, args.iou)
        total_tp += tp; total_fp += fp; total_fn += fn
        rows.append({
            "image": os.path.basename(path),
            "gt": len(gt), "pred": len(pred),
            "tp": tp, "fp": fp, "fn": fn,
        })

    precision = total_tp / (total_tp + total_fp) if total_tp + total_fp else 0.0
    recall = total_tp / (total_tp + total_fn) if total_tp + total_fn else 0.0
    f1 = 2 * precision * recall / (precision + recall) if precision + recall else 0.0
    summary = {
        "images": len(rows),
        "conf": args.conf,
        "iou": args.iou,
        "tp": total_tp, "fp": total_fp, "fn": total_fn,
        "precision": precision,
        "recall": recall,
        "f1": f1,
        "fp_per_frame": total_fp / len(rows) if rows else 0.0,
        "fp_per_minute_est": (total_fp / (len(rows) / args.fps / 60.0))
                              if rows and args.fps > 0 else None,
        "note": "fp_per_minute_est 仅在图片是连续视频帧时有效；离散选帧不要当严格结果。",
    }

    with open(os.path.join(args.out, "per_image.csv"), "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)
    with open(os.path.join(args.out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    print(json.dumps(summary, ensure_ascii=False, indent=2))
    print("results:", args.out)


if __name__ == "__main__":
    main()
