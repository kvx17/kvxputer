#!/usr/bin/env python3
"""One-shot YOLOX ONNX detector for kvxputerzero Vision (CPU, numpy + onnxruntime)."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

COCO = (
    "person,bicycle,car,motorcycle,airplane,bus,train,truck,boat,traffic light,fire hydrant,stop sign,"
    "parking meter,bench,bird,cat,dog,horse,sheep,cow,elephant,bear,zebra,giraffe,backpack,umbrella,handbag,tie,"
    "suitcase,frisbee,skis,snowboard,sports ball,kite,baseball bat,baseball glove,skateboard,surfboard,"
    "tennis racket,bottle,wine glass,cup,fork,knife,spoon,bowl,banana,apple,sandwich,orange,broccoli,carrot,"
    "hot dog,pizza,donut,cake,chair,couch,potted plant,bed,dining table,toilet,tv,laptop,mouse,remote,keyboard,"
    "cell phone,microwave,oven,toaster,sink,refrigerator,book,clock,vase,scissors,teddy bear,hair drier,"
    "toothbrush"
).split(",")


def _die_deps(msg: str) -> None:
    print(msg, file=sys.stderr)
    sys.exit(2)


def _import_numpy():
    try:
        import numpy as np  # noqa: PLC0415
    except ImportError:
        _die_deps("numpy missing")
    return np


def _import_ort():
    try:
        import onnxruntime as ort  # noqa: PLC0415
    except ImportError:
        _die_deps("onnxruntime missing")
    return ort


def _load_rgb(path: Path, np):
    try:
        from PIL import Image  # noqa: PLC0415

        return np.asarray(Image.open(path).convert("RGB"))
    except ImportError:
        pass
    try:
        out = subprocess.check_output(
            ["djpeg", "-outfile", "-", "-rgb", str(path)], stderr=subprocess.DEVNULL, timeout=30
        )
    except (FileNotFoundError, subprocess.CalledProcessError, subprocess.TimeoutExpired):
        _die_deps("need Pillow or djpeg to read JPEG")
    if len(out) < 8:
        _die_deps("jpeg read failed")
    # djpeg -rgb writes a PPM P6 stream to stdout
    if out.startswith(b"P6\n"):
        nl = out.index(b"\n", 3) + 1
        dims = out[3 : nl - 1].decode().split()
        w, h = int(dims[0]), int(dims[1])
        skip = out.index(b"\n", nl) + 1
        skip = out.index(b"\n", skip) + 1
        buf = np.frombuffer(out[skip:], dtype=np.uint8)
        return buf.reshape((h, w, 3))
    _die_deps("unexpected djpeg output")
    return None


def nms(np, boxes, scores, iou=0.45):
    x1, y1 = boxes[:, 0], boxes[:, 1]
    x2 = boxes[:, 0] + boxes[:, 2]
    y2 = boxes[:, 1] + boxes[:, 3]
    area, order, keep = boxes[:, 2] * boxes[:, 3], scores.argsort()[::-1], []
    while order.size:
        i, rest = order[0], order[1:]
        keep.append(i)
        inter = (
            np.clip(np.minimum(x2[i], x2[rest]) - np.maximum(x1[i], x1[rest]), 0, None)
            * np.clip(np.minimum(y2[i], y2[rest]) - np.maximum(y1[i], y1[rest]), 0, None)
        )
        order = rest[inter / (area[i] + area[rest] - inter + 1e-9) <= iou]
    return keep


def load_detector(np, ort, path: Path):
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = 3
    sess = ort.InferenceSession(str(path), opts, providers=["CPUExecutionProvider"])
    size, shape = sess.get_inputs()[0].shape[2], sess.get_outputs()[0].shape
    size = size if isinstance(size, int) else 416
    grids, strides = [], []
    for stride in (8, 16, 32):
        n = size // stride
        ys, xs = np.mgrid[0:n, 0:n]
        grids.append(np.stack((xs, ys), -1).reshape(-1, 2))
        strides.append(np.full((n * n, 1), stride))
    names = path.with_suffix(".txt")
    return {
        "sess": sess,
        "input": sess.get_inputs()[0].name,
        "size": size,
        "v8": all(isinstance(d, int) for d in shape[1:3]) and shape[1] < shape[2],
        "grid": np.concatenate(grids),
        "stride": np.concatenate(strides),
        "names": names.read_text().splitlines() if names.exists() else COCO,
    }


def detect(np, det, frame, threshold=0.4):
    size, h, w = det["size"], frame.shape[0], frame.shape[1]
    r = min(size / h, size / w)
    nh, nw = int(h * r), int(w * r)
    img = np.full((size, size, 3), 114, np.uint8)
    img[:nh, :nw] = frame[(np.arange(nh) / r).astype(int)][:, (np.arange(nw) / r).astype(int)]
    chw = img.transpose(2, 0, 1)[None]
    if det["v8"]:
        out = det["sess"].run(None, {det["input"]: chw.astype(np.float32) / 255})[0][0].T
        xy, wh, scores = out[:, :2], out[:, 2:4], out[:, 4:]
    else:
        out = det["sess"].run(None, {det["input"]: chw[:, ::-1].astype(np.float32)})[0][0]
        xy, wh = (out[:, :2] + det["grid"]) * det["stride"], np.exp(out[:, 2:4]) * det["stride"]
        scores = out[:, 4:5] * out[:, 5:]
    cls, conf = scores.argmax(1), scores.max(1)
    keep = conf > threshold
    boxes, conf, cls, names = np.hstack((xy - wh / 2, wh))[keep] / r, conf[keep], cls[keep], det["names"]
    out_boxes = []
    for i in nms(np, boxes, conf):
        label = names[cls[i]] if cls[i] < len(names) else str(int(cls[i]))
        x, y, bw, bh = map(int, boxes[i])
        out_boxes.append((label, float(conf[i]), x, y, bw, bh))
    return out_boxes


def _emit(frame, boxes) -> None:
    h, w = frame.shape[:2]
    print(f"SIZE {w} {h}", flush=True)
    for label, conf, x, y, bw, bh in boxes:
        print(f"{label} {conf:.4f} {x} {y} {bw} {bh}", flush=True)
    print(".", flush=True)


def _serve(model: Path, threshold: float) -> int:
    """Load YOLOX once and answer path-per-line requests. Import is the slow part."""
    np = _import_numpy()
    ort = _import_ort()
    det = load_detector(np, ort, model)
    print("READY", flush=True)
    for line in sys.stdin:
        path = line.strip()
        if not path or path == "QUIT":
            break
        image = Path(path)
        if not image.is_file():
            print(".", flush=True)
            continue
        frame = _load_rgb(image, np)
        _emit(frame, detect(np, det, frame, threshold))
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: yolox_detect.py model.onnx input.jpg [threshold]", file=sys.stderr)
        print("       yolox_detect.py model.onnx --serve [threshold]", file=sys.stderr)
        return 0
    model = Path(sys.argv[1])
    if not model.is_file():
        return 0
    if len(sys.argv) >= 3 and sys.argv[2] == "--serve":
        threshold = float(sys.argv[3]) if len(sys.argv) > 3 else 0.4
        return _serve(model, threshold)
    if len(sys.argv) < 3:
        print("usage: yolox_detect.py model.onnx input.jpg [threshold]", file=sys.stderr)
        return 0
    np = _import_numpy()
    ort = _import_ort()
    image = Path(sys.argv[2])
    threshold = float(sys.argv[3]) if len(sys.argv) > 3 else 0.4
    if not image.is_file():
        return 0
    frame = _load_rgb(image, np)
    _emit(frame, detect(np, load_detector(np, ort, model), frame, threshold))
    return 0


if __name__ == "__main__":
    sys.exit(main())