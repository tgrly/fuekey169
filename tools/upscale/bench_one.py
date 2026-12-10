#!/usr/bin/env python3
"""Single-frame benchmark for OpenCV dnn_superres models."""
import sys, time, json
import cv2

def run(model_path, model_name, scale, inp, outp):
    sr = cv2.dnn_superres.DnnSuperResImpl_create()
    sr.readModel(model_path)
    sr.setModel(model_name, scale)
    img = cv2.imread(inp)
    assert img is not None, inp
    t0 = time.time()
    out = sr.upsample(img)
    dt = time.time() - t0
    cv2.imwrite(outp, out)
    return {"model": model_name, "scale": scale, "in": list(img.shape), "out": list(out.shape), "sec": round(dt, 3)}

if __name__ == "__main__":
    inp = sys.argv[1]
    results = []
    for mp, mn, sc, outp in [
        ("models/FSRCNN_x4.pb", "fsrcnn", 4, "work/test1/frame_0013_fsrcnn_x4.png"),
        ("models/EDSR_x4.pb", "edsr", 4, "work/test1/frame_0013_edsr_x4.png"),
    ]:
        r = run(mp, mn, sc, inp, outp)
        print(json.dumps(r), flush=True)
        results.append(r)
