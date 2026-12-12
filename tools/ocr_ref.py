"""Reference OCR pipeline (PC) that the PS5 C++ code mirrors step for step.

    python -I tools/ocr_ref.py image.png [x y w h]

1. detection: PP-OCRv5 mobile det on the (cropped) grayscale image
   - resize so the long side is <= DET_LIMIT, both sides multiples of 32
   - normalise with ImageNet mean/std (gray copied to 3 channels)
   - probability map > DET_THRESH, 4-connected components
   - box = component bounding rect, score = mean prob inside the component
   - keep score >= BOX_THRESH, grow the box (DB "unclip") by area*ratio/perimeter
2. recognition: VieSVTR v7 on each box (height 64, width rounded to 4)
   - greedy CTC over 229 Vietnamese characters
3. lines are sorted top to bottom, then left to right
"""
import json
import os
import sys
import time

import numpy as np
import onnxruntime as ort
from PIL import Image
from scipy import ndimage

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "models", "ocr")
DET = os.path.join(ROOT, "ppocrv5_det", "inference.onnx")
REC = os.path.join(ROOT, "viesvtr_src", "weights", "viesvtr_v7.onnx")

DET_LIMIT = 960
DET_THRESH = 0.3
BOX_THRESH = 0.6
UNCLIP = 1.6
MIN_SIDE = 3

VOCAB = (
    "aAàÀảẢãÃáÁạẠăĂằẰẳẲẵẴắẮặẶâÂầẦẩẨẫẪấẤậẬbBcCdDđĐeEèÈẻẺẽẼéÉẹẸêÊềỀểỂễỄếẾệỆ"
    "fFgGhHiIìÌỉỈĩĨíÍịỊjJkKlLmMnNoOòÒỏỎõÕóÓọỌôÔồỒổỔỗỖốỐộỘơƠờỜởỞỡỠớỚợỢpPqQrR"
    "sStTuUùÙủỦũŨúÚụỤưƯừỪửỬữỮứỨựỰvVwWxXyYỳỲỷỶỹỸýÝỵỴzZ0123456789"
    "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ "
)


def resize(gray, w, h):
    return np.asarray(Image.fromarray(gray).resize((w, h), Image.BILINEAR))


class Ocr:
    def __init__(self, threads=2):
        so = ort.SessionOptions()
        so.intra_op_num_threads = threads
        so.inter_op_num_threads = 1
        self.det = ort.InferenceSession(DET, so, providers=["CPUExecutionProvider"])
        self.rec = ort.InferenceSession(REC, so, providers=["CPUExecutionProvider"])

    def detect(self, gray):
        h, w = gray.shape
        r = min(1.0, DET_LIMIT / max(h, w))
        nh = max(32, int(round(h * r / 32)) * 32)
        nw = max(32, int(round(w * r / 32)) * 32)
        img = resize(gray, nw, nh).astype(np.float32) / 255.0
        mean = np.array([0.485, 0.456, 0.406], np.float32)[:, None, None]
        std = np.array([0.229, 0.224, 0.225], np.float32)[:, None, None]
        x = ((np.stack([img] * 3) - mean) / std)[None]
        prob = self.det.run(None, {"x": x})[0][0, 0]
        mask = prob > DET_THRESH
        lab, n = ndimage.label(mask)
        sx, sy = w / nw, h / nh
        boxes = []
        for i, sl in enumerate(ndimage.find_objects(lab)):
            ys, xs = sl
            bh, bw = ys.stop - ys.start, xs.stop - xs.start
            if min(bh, bw) < MIN_SIDE:
                continue
            comp = lab[sl] == i + 1
            score = float(prob[sl][comp].mean())
            if score < BOX_THRESH:
                continue
            d = bw * bh * UNCLIP / (2 * (bw + bh))
            x0 = max(0, int((xs.start - d) * sx))
            y0 = max(0, int((ys.start - d) * sy))
            x1 = min(w, int(np.ceil((xs.stop + d) * sx)))
            y1 = min(h, int(np.ceil((ys.stop + d) * sy)))
            boxes.append((x0, y0, x1, y1, score))
        boxes.sort(key=lambda b: (round(b[1] / 16), b[0]))
        return boxes, (nw, nh)

    def recognize(self, gray):
        h, w = gray.shape
        tw = int(np.ceil(64 * w / h / 4) * 4)
        tw = max(32, min(tw, 1600))
        img = resize(gray, tw, 64).astype(np.float32) / 255.0
        x = ((np.stack([img] * 3) - 0.5) / 0.5)[None]
        logits = self.rec.run(None, {"image": x})[0][0]
        ids = logits.argmax(-1)
        e = np.exp(logits - logits.max(-1, keepdims=True))
        conf = (e.max(-1) / e.sum(-1))
        out, prev = [], -1
        for i in ids:
            if i != prev and i != 0:
                out.append(VOCAB[i - 1])
            prev = i
        keep = ids != 0
        return "".join(out), float(conf[keep].mean()) if keep.any() else 0.0

    def __call__(self, gray):
        t0 = time.perf_counter()
        boxes, det_size = self.detect(gray)
        t1 = time.perf_counter()
        lines = []
        for x0, y0, x1, y1, s in boxes:
            text, conf = self.recognize(gray[y0:y1, x0:x1])
            lines.append({"box": [x0, y0, x1, y1], "det": round(s, 3), "text": text, "conf": round(conf, 3)})
        t2 = time.perf_counter()
        return lines, {"det_ms": round((t1 - t0) * 1e3, 1), "rec_ms": round((t2 - t1) * 1e3, 1),
                       "det_size": det_size}


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    im = np.asarray(Image.open(sys.argv[1]).convert("L"))
    if len(sys.argv) >= 6:
        x, y, w, h = map(int, sys.argv[2:6])
        im = im[y:y + h, x:x + w]
    ocr = Ocr()
    ocr(im)  # warm-up
    lines, t = ocr(im)
    for ln in lines:
        print(f"{ln['box']} det {ln['det']:.2f} conf {ln['conf']:.2f}  {ln['text']}")
    print(json.dumps(t))


if __name__ == "__main__":
    main()
