#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
11_accuracy_test / accuracy_eval

读取 accuracy_dump 产出的 images / labels / preds：
  images/   源帧
  labels/   YOLO 标注 0 cx cy w h
  preds/    每帧同名 txt：x1 y1 x2 y2 score

做 person 检测的一对一 IoU 匹配，输出：
  per_image.csv
  summary.json
  accuracy_report.xlsx（含 TP/FP/FN 统计与图表）

依赖：openpyxl、Pillow。建议在 Windows/宿主 Python 运行。
"""

import argparse
import csv
import glob
import json
import os
import sys

from openpyxl import Workbook
from openpyxl.chart import BarChart, LineChart, Reference
from openpyxl.styles import Alignment, Font, PatternFill
from openpyxl.utils import get_column_letter

try:
    from PIL import Image
except ImportError:
    Image = None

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
            boxes.append([(cx - bw / 2.0) * w, (cy - bh / 2.0) * h,
                          (cx + bw / 2.0) * w, (cy + bh / 2.0) * h, 1.0])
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
    tp = sum(1 for x in gt_used if x)
    fp = sum(1 for x in pred_used if not x)
    fn = sum(1 for x in gt_used if not x)
    return tp, fp, fn


def image_size(path, default_w, default_h):
    if Image is not None:
        try:
            w, h = Image.open(path).size
            return w, h
        except Exception:
            pass
    return default_w, default_h


def style_header(ws, row, ncols):
    fill = PatternFill("solid", fgColor="1F4E78")
    for c in range(1, ncols + 1):
        cell = ws.cell(row, c)
        cell.font = Font(bold=True, color="FFFFFF")
        cell.fill = fill
        cell.alignment = Alignment(horizontal="center", vertical="center")


def make_excel(rows, summary, out_path):
    wb = Workbook()
    ws = wb.active
    ws.title = "Summary"

    ws["A1"] = "RK3568 person 检测准确率"
    ws["A1"].font = Font(bold=True, size=16)
    ws.merge_cells("A1:F1")

    labels = [
        ("images", summary["images"]),
        ("conf", summary["conf"]),
        ("IoU", summary["iou"]),
        ("TP", summary["tp"]),
        ("FP", summary["fp"]),
        ("FN", summary["fn"]),
        ("Precision", summary["precision"]),
        ("Recall", summary["recall"]),
        ("F1", summary["f1"]),
        ("FP/frame", summary["fp_per_frame"]),
        ("FP/min (if continuous)", summary["fp_per_minute_est"]),
    ]
    r = 3
    for k, v in labels:
        ws.cell(r, 1, k)
        ws.cell(r, 2, v)
        r += 1
    ws["A5"].font = Font(bold=True)
    ws["B7"].number_format = "0.0000"
    ws["B8"].number_format = "0.0000"
    ws["B9"].number_format = "0.0000"

    # Chart 1: TP/FP/FN
    ws["D3"] = "类别"
    ws["E3"] = "数量"
    ws["D4"] = "TP"; ws["E4"] = summary["tp"]
    ws["D5"] = "FP"; ws["E5"] = summary["fp"]
    ws["D6"] = "FN"; ws["E6"] = summary["fn"]
    style_header(ws, 3, 5)
    bar = BarChart()
    bar.title = "TP / FP / FN"
    bar.y_axis.title = "Count"
    bar.x_axis.title = "Category"
    data = Reference(ws, min_col=5, min_row=3, max_row=6)
    cats = Reference(ws, min_col=4, min_row=4, max_row=6)
    bar.add_data(data, titles_from_data=True)
    bar.set_categories(cats)
    bar.height = 8
    bar.width = 14
    ws.add_chart(bar, "D8")

    ws.column_dimensions["A"].width = 28
    ws.column_dimensions["B"].width = 18
    ws.column_dimensions["D"].width = 16
    ws.column_dimensions["E"].width = 12

    ws2 = wb.create_sheet("PerImage")
    headers = ["image", "gt", "pred", "TP", "FP", "FN"]
    ws2.append(headers)
    style_header(ws2, 1, len(headers))
    for row in rows:
        ws2.append([row["image"], row["gt"], row["pred"],
                    row["tp"], row["fp"], row["fn"]])
    for col in range(1, len(headers) + 1):
        ws2.column_dimensions[get_column_letter(col)].width = 18
    ws2.freeze_panes = "A2"

    line = LineChart()
    line.title = "Per-image TP / FP / FN"
    line.y_axis.title = "Count"
    line.x_axis.title = "Image index"
    data2 = Reference(ws2, min_col=4, max_col=6, min_row=1,
                      max_row=max(2, fs_row(rows)))
    cats2 = Reference(ws2, min_col=1, min_row=2,
                      max_row=max(2, fs_row(rows)))
    line.add_data(data2, titles_from_data=True)
    line.set_categories(cats2)
    line.height = 8
    line.width = 18
    ws2.add_chart(line, "H2")

    wb.save(out_path)
    return out_path


def fs_row(rows):
    return len(rows) + 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--images", required=True)
    ap.add_argument("--labels", required=True)
    ap.add_argument("--preds", required=True)
    ap.add_argument("--out", default="./accuracy_eval_results")
    ap.add_argument("--conf", type=float, default=0.0)
    ap.add_argument("--iou", type=float, default=MATCH_IOU)
    ap.add_argument("--fps", type=float, default=0.0,
                    help="仅在图片是连续视频帧时指定，用于估算 FP/分钟；离散选帧保持 0")
    ap.add_argument("--width", type=int, default=1280)
    ap.add_argument("--height", type=int, default=720)
    args = ap.parse_args()

    imgs = list_images(args.images)
    if not imgs:
        print("no images:", args.images)
        sys.exit(2)
    os.makedirs(args.out, exist_ok=True)

    rows = []
    total_tp = total_fp = total_fn = 0
    for path in imgs:
        stem = os.path.splitext(os.path.basename(path))[0]
        w, h = image_size(path, args.width, args.height)
        gt = read_gt(os.path.join(args.labels, stem + ".txt"), w, h)
        pred = read_pred(os.path.join(args.preds, stem + ".txt"), args.conf)
        tp, fp, fn = match(gt, pred, args.iou)
        total_tp += tp; total_fp += fp; total_fn += fn
        rows.append({"image": os.path.basename(path), "gt": len(gt),
                     "pred": len(pred), "tp": tp, "fp": fp, "fn": fn})

    p = total_tp / (total_tp + total_fp) if total_tp + total_fp else 0.0
    rec = total_tp / (total_tp + total_fn) if total_tp + total_fn else 0.0
    f1 = 2 * p * rec / (p + rec) if p + rec else 0.0
    summary = {
        "images": len(rows), "conf": args.conf, "iou": args.iou,
        "tp": total_tp, "fp": total_fp, "fn": total_fn,
        "precision": p, "recall": rec, "f1": f1,
        "fp_per_frame": total_fp / len(rows) if rows else 0.0,
        "fp_per_minute_est": (total_fp / (len(rows) / args.fps / 60.0))
                              if rows and args.fps > 0 else None,
        "note": "fp_per_minute_est 仅在图片是连续视频帧时有效；离散选帧不要当严格结果。",
    }

    with open(os.path.join(args.out, "per_image.csv"), "w", newline="",
              encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)
    with open(os.path.join(args.out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    xlsx = os.path.join(args.out, "accuracy_report.xlsx")
    make_excel(rows, summary, xlsx)

    print(json.dumps(summary, ensure_ascii=False, indent=2))
    print("results:", args.out)
    print("excel:", xlsx)


if __name__ == "__main__":
    main()
