#!/usr/bin/env python3
"""Train the car's risk advisor: a 5-8-1 neural network (tanh hidden layer, sigmoid output).

Learns, from the simulator's earlier runs on the QNX-enabled cars, how likely a car's situation is
to end in a crash within HORIZON_S seconds. Inputs are what the car itself knows (the same
five features the driving program computes, decide.c decide_features):

  f0  own speed / 30 m/s
  f1  gap to the nearest thing ahead in its lane, as a share of what its lidar sees
      (nothing seen: 1)
  f2  how fast that gap closes / 30 m/s (clipped to -1..1; nothing seen: 0)
  f3  how far the lidar sees / 120 m (fog)
  f4  closing speed / gap, i.e. 1 / time to reach it (clipped to 0..2)

Training runs: runs/exp-*-s1 and -s2 (the experiments, mostly at 80 km/h) and runs/train-*
(tools/advisor_data.sh: the fog pile-up and the crash site at 30-80 km/h in thick and lighter
fog, so the model sees how risk changes with speed). Held out for checking: runs/exp-*-s3,
never trained on.
Writes car/include/advisor_model.h. Standard-library Python only.

  tools/train_advisor.py [--epochs N] [--seed S]
"""
import argparse
import glob
import json
import math
import os
import random
import sys

HORIZON_S = 3.0
STEP = 5                     # every 5th frame: 0.25 s at 20 frames per second
NIN, NH = 5, 8
CAR_L = 4.5
ROOT = os.path.join(os.path.dirname(__file__), "..")


def clip(x, lo, hi):
    return lo if x < lo else hi if x > hi else x


def features(v, gap, closing, rng):
    seen = gap is not None and gap < rng
    g = gap if seen else rng
    c = closing if seen else 0.0
    return [v / 30.0, g / max(rng, 1.0), clip(c / 30.0, -1, 1), rng / 120.0,
            clip(c / max(g, 1.0), 0, 2) if c > 0 else 0.0]


def samples(run_dir):
    """(features, label, car, t, t_crash) for every car every STEP frames, until it crashes."""
    lines = open(os.path.join(run_dir, "world.jsonl")).read().splitlines()
    head = json.loads(lines[0])
    rng = head.get("lidar_range") or 120.0
    frames = [json.loads(line) for line in lines[1:]]
    crash_t = {}
    for f in frames:
        for c in f["cars"]:
            if c["crashed"] and c["id"] not in crash_t:
                crash_t[c["id"]] = f["t"]
    out = []
    for k in range(0, len(frames) - 1, STEP):
        f = frames[k]
        bodies = [(c["id"], c["x"], c["y"], c["v"], c["dir"], CAR_L) for c in f["cars"]]
        bodies += [(o["id"], o["x"], o["y"], 0.0, 1, o["l"]) for o in f.get("obstacles", [])]
        for c in f["cars"]:
            if c["crashed"]:
                continue
            best = None
            for (oid, ox, oy, ov, od, ol) in bodies:
                if oid == c["id"] or abs(oy - c["y"]) > 1.75:
                    continue
                ahead = (ox - c["x"]) * c["dir"]
                if ahead <= 0:
                    continue
                gap = ahead - (CAR_L + ol) / 2
                if best is None or gap < best[0]:
                    closing = c["v"] - ov * (od * c["dir"])     # same way: v - v_o; head-on: v + v_o
                    best = (max(gap, 0.0), closing)
            gap, closing = best if best else (None, 0.0)
            tc = crash_t.get(c["id"])
            label = 1 if tc is not None and 0 <= tc - f["t"] <= HORIZON_S else 0
            out.append((features(c["v"], gap, closing, rng), label, c["id"], f["t"], tc))
    return out


def forward(W1, b1, W2, b2, x):
    h = [math.tanh(b1[j] + sum(W1[j][i] * x[i] for i in range(NIN))) for j in range(NH)]
    z = b2 + sum(W2[j] * h[j] for j in range(NH))
    return h, 1.0 / (1.0 + math.exp(-clip(z, -30, 30)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int, default=40)
    ap.add_argument("--seed", type=int, default=7)
    a = ap.parse_args()
    random.seed(a.seed)
    runs = sorted(d for d in glob.glob(os.path.join(ROOT, "runs", "exp-*-s[123]")) +
                  glob.glob(os.path.join(ROOT, "runs", "train-*"))
                  if os.path.isdir(d) and os.path.exists(os.path.join(d, "world.jsonl")))
    train, held = [], {}
    for d in runs:
        s = samples(d)
        if d.endswith("-s3"):
            held[os.path.basename(d)] = s
        else:
            train += s
    pos = [s for s in train if s[1]]
    neg = [s for s in train if not s[1]]
    if not pos:
        sys.exit("no crashes in the training runs: nothing to learn from")
    random.shuffle(neg)
    neg = neg[:max(len(pos) * 8, 4000)]
    data = [(s[0], s[1]) for s in pos + neg]
    w_pos = len(neg) / len(pos)                 # balance the classes
    print(f"training: {len(runs) - len(held)} runs, {len(pos)} positive and {len(neg)} negative samples "
          f"(positive weight {w_pos:.1f}); held out: {len(held)} runs", file=sys.stderr)

    W1 = [[random.gauss(0, 0.5) for _ in range(NIN)] for _ in range(NH)]
    b1 = [0.0] * NH
    W2 = [random.gauss(0, 0.5) for _ in range(NH)]
    b2 = 0.0
    lr = 0.05
    for ep in range(a.epochs):
        random.shuffle(data)
        loss = 0.0
        for x, y in data:
            h, p = forward(W1, b1, W2, b2, x)
            w = w_pos if y else 1.0
            loss += -w * (math.log(max(p, 1e-9)) if y else math.log(max(1 - p, 1e-9)))
            g = w * (p - y)                        # d loss / d z
            for j in range(NH):
                gh = g * W2[j] * (1 - h[j] * h[j])
                W2[j] -= lr * g * h[j]
                b1[j] -= lr * gh
                for i in range(NIN):
                    W1[j][i] -= lr * gh * x[i]
            b2 -= lr * g
        if ep % 10 == 9:
            print(f"  epoch {ep + 1}: loss {loss / len(data):.3f}", file=sys.stderr)
            lr *= 0.6

    # check on the held-out runs (seed 3): never seen in training
    tp = fp = fn = tn = 0
    lead = []                     # for cars that crashed: seconds of warning before the crash
    clear_fp = clear_n = 0        # clear road (lidar 120 m): how often it calls for caution
    for name, ss in held.items():
        first = {}
        for x, y, car, t, tc in ss:
            r = forward(W1, b1, W2, b2, x)[1] > 0.5
            tp += r and y
            fp += r and not y
            fn += (not r) and y
            tn += (not r) and not y
            if x[3] > 0.9:
                clear_n += 1
                clear_fp += r
            if r and tc is not None and car not in first and t <= tc:
                first[car] = tc - t
        crashed = {car for _, _, car, _, tc in ss if tc is not None}
        lead += [first.get(car, 0.0) for car in crashed]
    lead.sort()
    prec = tp / max(tp + fp, 1)
    rec = tp / max(tp + fn, 1)
    med = lead[len(lead) // 2] if lead else 0
    warned = sum(1 for s in lead if s > 0)
    summary = (f"held-out runs (seed 3, never trained on): {len(held)}; risk > 0.5 caught {rec:.0%} of the "
               f"moments 3 s before a crash (precision {prec:.0%}); {warned} of {len(lead)} crashing cars "
               f"flagged beforehand, median {med:.1f} s before the crash; clear road: risk > 0.5 in "
               f"{clear_fp / max(clear_n, 1):.1%} of moments")
    print(summary, file=sys.stderr)

    def f(v):
        return f"{v:.6f}f"

    out = os.path.join(ROOT, "car", "include", "advisor_model.h")
    with open(out, "w") as o:
        o.write("/* Risk advisor weights: generated by tools/train_advisor.py, do not edit.\n"
                f" * A {NIN}-{NH}-1 network (tanh, sigmoid) predicting a crash within {HORIZON_S:.0f} s.\n"
                f" * Trained on {len(runs) - len(held)} runs (exp-*-s1, -s2, train-*): {len(pos)} positive, {len(neg)} negative samples.\n"
                f" * {summary}.\n */\n")
        o.write("#ifndef ADVISOR_MODEL_H\n#define ADVISOR_MODEL_H\n")
        o.write(f"#define ADV_NH {NH}\n")
        o.write("static const float ADV_W1[ADV_NH][5] = {\n" +
                ",\n".join("    { " + ", ".join(f(w) for w in row) + " }" for row in W1) + "\n};\n")
        o.write("static const float ADV_B1[ADV_NH] = { " + ", ".join(f(b) for b in b1) + " };\n")
        o.write("static const float ADV_W2[ADV_NH] = { " + ", ".join(f(w) for w in W2) + " };\n")
        o.write(f"#define ADV_B2 {f(b2)}\n#endif\n")
    print(f"wrote {os.path.relpath(out, ROOT)}", file=sys.stderr)


if __name__ == "__main__":
    main()
