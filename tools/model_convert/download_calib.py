#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
从 Wikimedia Commons 下载 person/people/pedestrian 图片作为 RKNN 校准集。

不需要标注；只用于量化校准。下载 300 张左右到 calib/。
"""

import hashlib
import json
import os
import sys
import time
import urllib.parse
import urllib.request

from PIL import Image

OUT = "calib"
TARGET = 300
TERMS = [
    "person",
    "people",
    "pedestrian",
    "crowd",
    "portrait photograph",
    "standing person",
    "walking person",
    "human",
]
API = "https://commons.wikimedia.org/w/api.php"
UA = "Mozilla/5.0 (X11; Linux x86_64) RKNN-Calib/1.0"


def api_search(term, limit=50):
    params = {
        "action": "query",
        "generator": "search",
        "gsrsearch": term + " filetype:bitmap",
        "gsrnamespace": "6",
        "gsrlimit": str(limit),
        "prop": "imageinfo",
        "iiprop": "url",
        "iiurlwidth": "640",
        "format": "json",
    }
    url = API + "?" + urllib.parse.urlencode(params)
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read().decode("utf-8"))


def download(url, path):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read()
    if len(data) < 5000:
        return False
    with open(path, "wb") as f:
        f.write(data)

    try:
        with Image.open(path) as im:
            im.verify()
        with Image.open(path) as im:
            if im.width < 100 or im.height < 100:
                os.remove(path)
                return False
            # 统一成 RGB JPEG，避免 PNG/CMYK/动画混入
            rgb = im.convert("RGB")
            rgb.save(path, "JPEG", quality=92)
    except Exception:
        try:
            os.remove(path)
        except OSError:
            pass
        return False
    return True


def main():
    os.makedirs(OUT, exist_ok=True)
    seen = set()
    manifest = []
    count = 0

    for term in TERMS:
        if count >= TARGET:
            break
        print("search:", term)
        try:
            data = api_search(term)
        except Exception as e:
            print("  search failed:", e)
            continue

        pages = data.get("query", {}).get("pages", {})
        for page in pages.values():
            if count >= TARGET:
                break

            title = page.get("title", "")
            info = (page.get("imageinfo") or [{}])[0]
            url = info.get("thumburl") or info.get("url")
            if not url:
                continue
            # thumburl 可能带 ?utm_source=...，不能直接 endswith
            path_only = urllib.parse.urlparse(url).path.lower()
            if not path_only.endswith((".jpg", ".jpeg", ".png")):
                continue
            if url in seen:
                continue
            seen.add(url)

            digest = hashlib.md5(url.encode("utf-8")).hexdigest()[:12]
            path = os.path.join(OUT, "person_%04d_%s.jpg" % (count, digest))
            try:
                if download(url, path):
                    count += 1
                    manifest.append("%s\t%s" % (title, url))
                    print("  [%d] %s" % (count, os.path.basename(path)))
                else:
                    print("  skip invalid:", title)
            except Exception as e:
                print("  download failed:", title, e)

            time.sleep(0.05)

    with open(os.path.join(OUT, "SOURCES.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(manifest) + "\n")

    print("downloaded:", count)
    if count < 200:
        print("WARNING: fewer than 200 valid images")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
