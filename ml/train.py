"""Train, validate and export the DoseBox handling-state classifier.

    python ml/train.py                       # real board data in data/
    python ml/train.py --data ml/synthetic_data --results ml/results/synthetic   # smoke test

Steps
  1. Windows from board recordings (dataset.py): split by SESSION, test windows non-overlapping.
  2. 16 features per window (features.py, mirrored in firmware/App/Model/features.c).
  3. Model selection on the TRAINING sessions only (leave-one-session-out CV, macro-F1).
  4. Final MLP fitted on all training windows; evaluated ONCE on the held-out test sessions.
  5. Threshold baseline fitted on the training windows and evaluated on the same test windows.
  6. Export to firmware/App/Model/model_data.h: weights, standardisation, baseline thresholds and
     reference test windows that the board re-computes in its self-test.
"""
import argparse
import datetime
import hashlib
import itertools
import json
import os
import sys
import warnings

import numpy as np
import sklearn
from sklearn.exceptions import ConvergenceWarning
from sklearn.metrics import confusion_matrix, f1_score, precision_recall_fscore_support
from sklearn.neural_network import MLPClassifier
from sklearn.preprocessing import StandardScaler

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dataset  # noqa: E402
from features import CLASSES, FEATURE_NAMES, SAMPLE_COLUMNS, WIN_LEN, extract_many  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GRID_HIDDEN = [(16,), (24, 12), (32, 16)]
GRID_ALPHA = (1e-4, 1e-3, 1e-2, 1e-1, 1.0)
MIN_TRAIN, MIN_TEST = 30, 10   # windows per class required by the lab sheet


# ------------------------------------------------------------------------------- model ----
def balance(X, y, rng):
    """Oversample minority classes so every class has as many training windows as the largest."""
    counts = np.bincount(y, minlength=len(CLASSES))
    target = counts.max()
    idx = []
    for c in range(len(CLASSES)):
        ci = np.flatnonzero(y == c)
        if len(ci):
            idx.append(np.concatenate([ci, rng.choice(ci, target - len(ci))]) if len(ci) < target else ci)
    idx = np.concatenate(idx)
    return X[idx], y[idx]


def fit(X, y, hidden, alpha, seed):
    rng = np.random.default_rng(seed)
    scaler = StandardScaler().fit(X)
    scale = np.where(scaler.scale_ < 1e-6, 1.0, scaler.scale_)
    scaler.scale_ = scale
    Xb, yb = balance(scaler.transform(X), y, rng)
    mlp = MLPClassifier(hidden_layer_sizes=hidden, activation="relu", alpha=alpha, max_iter=3000,
                        learning_rate_init=3e-3, random_state=seed)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", ConvergenceWarning)
        mlp.fit(Xb, yb)
    return scaler, mlp


def forward_f32(scaler, mlp, X):
    """The exact computation of classifier.c, in float32. Returns softmax probabilities."""
    a = ((X.astype(np.float32) - scaler.mean_.astype(np.float32)) / scaler.scale_.astype(np.float32))
    n = len(mlp.coefs_)
    for i, (W, b) in enumerate(zip(mlp.coefs_, mlp.intercepts_)):
        a = a @ W.astype(np.float32) + b.astype(np.float32)
        if i < n - 1:
            a = np.maximum(a, 0)
    if a.shape[1] == 1:   # sklearn binary special case cannot happen with 4 classes
        raise RuntimeError("need 4 classes")
    a = a - a.max(axis=1, keepdims=True)
    e = np.exp(a)
    return e / e.sum(axis=1, keepdims=True)


# ---------------------------------------------------------------------------- baseline ----
def baseline_predict(F, th):
    out = np.full(len(F), CLASSES.index("RESTING"))
    carry = (F[:, 9] > th["gstd_carry"]) | (F[:, 4] > th["astd_carry"])
    out[carry] = CLASSES.index("CARRIED")
    out[F[:, 2] < th["az_lid"]] = CLASSES.index("LID_OPEN")
    out[F[:, 6] > th["jerk_knock"]] = CLASSES.index("KNOCKED")
    return out


def fast_macro_f1(y, p, k=4):
    cm = np.bincount(y * k + p, minlength=k * k).reshape(k, k)
    tp = np.diag(cm).astype(float)
    denom = cm.sum(0) + cm.sum(1)
    return float(np.mean(np.where(denom > 0, 2 * tp / np.maximum(denom, 1), 0.0)))


def fit_baseline(F, y):
    """Grid search of the four thresholds on the training windows (macro-F1)."""
    def grid(col, n=12):
        return np.unique(np.quantile(F[:, col], np.linspace(0.05, 0.95, n)))
    best, best_th = -1, None
    for jk, az, gs, as_ in itertools.product(grid(6), grid(2), grid(9), grid(4)):
        th = {"jerk_knock": float(jk), "az_lid": float(az), "gstd_carry": float(gs), "astd_carry": float(as_)}
        s = fast_macro_f1(y, baseline_predict(F, th))
        if s > best:
            best, best_th = s, th
    return best_th


# ----------------------------------------------------------------------------- metrics ----
def report(y, p):
    labels = list(range(len(CLASSES)))
    cm = confusion_matrix(y, p, labels=labels)
    pr, rc, f1, sup = precision_recall_fscore_support(y, p, labels=labels, average=None, zero_division=0)
    return {
        "accuracy": float((y == p).mean()) if len(y) else 0.0,
        "macro_f1": float(f1.mean()),
        "confusion": cm.tolist(),
        "per_class": {CLASSES[i]: {"precision": float(pr[i]), "recall": float(rc[i]), "f1": float(f1[i]),
                                   "support": int(sup[i])} for i in labels},
    }


def md_confusion(cm):
    head = "| true \\ predicted | " + " | ".join(CLASSES) + " |\n|---|" + "---|" * len(CLASSES) + "\n"
    return head + "".join(f"| **{CLASSES[i]}** | " + " | ".join(str(v) for v in row) + " |\n"
                          for i, row in enumerate(cm))


def md_per_class(r):
    s = "| class | precision | recall | F1 | test windows |\n|---|---|---|---|---|\n"
    for c in CLASSES:
        m = r["per_class"][c]
        s += f"| {c} | {m['precision']:.3f} | {m['recall']:.3f} | {m['f1']:.3f} | {m['support']} |\n"
    return s


# ------------------------------------------------------------------------------ export ----
def c_float(x, digits=9):
    s = f"{float(x):.{digits}g}"
    if not any(ch in s for ch in ".eni"):   # "0" -> "0.0": "0f" is not a valid C literal
        s += ".0"
    return s + "f"


def c_floats(v, per_line=8):
    v = [c_float(x) for x in np.ravel(v)]
    return ",\n  ".join(", ".join(v[i:i + per_line]) for i in range(0, len(v), per_line))


def export_header(path, scaler, mlp, th, tests, model_id, placeholder, meta):
    layers = list(zip(mlp.coefs_, mlp.intercepts_))
    widths = [W.shape[0] for W, _ in layers] + [layers[-1][0].shape[1]]
    L = []
    L.append("/* model_data.h - GENERATED by ml/train.py. Do not edit by hand. */")
    L.append(f"/* {json.dumps(meta)} */")
    L.append("#ifndef MODEL_DATA_H\n#define MODEL_DATA_H\n")
    L.append('#include "features.h"\n')
    L.append(f'#define MODEL_ID "{model_id}"')
    L.append(f"#define MODEL_IS_PLACEHOLDER {1 if placeholder else 0}")
    L.append(f"#define MODEL_N_LAYERS {len(layers)}")
    L.append(f"#define MODEL_MAX_WIDTH {max(widths)}")
    L.append(f"#if MODEL_MAX_WIDTH < N_FEATURES\n#error width\n#endif")
    L.append(f"static const int MODEL_LAYER_IN[MODEL_N_LAYERS] = {{{', '.join(str(W.shape[0]) for W, _ in layers)}}};")
    L.append(f"static const int MODEL_LAYER_OUT[MODEL_N_LAYERS] = {{{', '.join(str(W.shape[1]) for W, _ in layers)}}};")
    L.append(f"static const float MODEL_FEAT_MEAN[N_FEATURES] = {{\n  {c_floats(scaler.mean_)}\n}};")
    L.append(f"static const float MODEL_FEAT_SCALE[N_FEATURES] = {{\n  {c_floats(scaler.scale_)}\n}};")
    for i, (W, b) in enumerate(layers):
        L.append(f"static const float MODEL_W{i}[{W.shape[1]} * {W.shape[0]}] = {{  /* [out][in] */\n  {c_floats(W.T)}\n}};")
        L.append(f"static const float MODEL_B{i}[{W.shape[1]}] = {{\n  {c_floats(b)}\n}};")
    L.append("static const float *const MODEL_WEIGHTS[MODEL_N_LAYERS] = {" + ", ".join(f"MODEL_W{i}" for i in range(len(layers))) + "};")
    L.append("static const float *const MODEL_BIASES[MODEL_N_LAYERS] = {" + ", ".join(f"MODEL_B{i}" for i in range(len(layers))) + "};\n")
    L.append("/* Threshold baseline (fitted on the training windows) */")
    L.append(f"#define BASE_JERK_KNOCK {c_float(th['jerk_knock'], 6)}")
    L.append(f"#define BASE_AZ_LID     {c_float(th['az_lid'], 6)}")
    L.append(f"#define BASE_GSTD_CARRY {c_float(th['gstd_carry'], 6)}")
    L.append(f"#define BASE_ASTD_CARRY {c_float(th['astd_carry'], 6)}\n")
    L.append("/* Reference test windows (held-out data) for the on-board and native self-tests */")
    L.append(f"#define MODEL_N_TESTS {len(tests)}")
    L.append("static const sample_t MODEL_TEST_WINDOWS[MODEL_N_TESTS][WIN_LEN] = {")
    for t in tests:
        rows = ",".join("{" + ", ".join(f"{float(v):.4f}f" for v in r) + "}" for r in t["x"])
        L.append("  {" + rows + "},")
    L.append("};")
    L.append("static const float MODEL_TEST_FEATURES[MODEL_N_TESTS][N_FEATURES] = {")
    L.extend("  {" + c_floats(t["f"], 16) + "}," for t in tests)
    L.append("};")
    L.append("static const float MODEL_TEST_PROBS[MODEL_N_TESTS][4] = {")
    L.extend("  {" + c_floats(t["p"], 4) + "}," for t in tests)
    L.append("};")
    L.append("static const int MODEL_TEST_CLASS[MODEL_N_TESTS] = {" + ", ".join(str(t["cls"]) for t in tests) + "};")
    L.append("static const int MODEL_TEST_BASELINE[MODEL_N_TESTS] = {" + ", ".join(str(t["base"]) for t in tests) + "};")
    L.append("\n#endif /* MODEL_DATA_H */\n")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(L))


# -------------------------------------------------------------------------------- main ----
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", default=os.path.join(ROOT, "data"))
    ap.add_argument("--results", default=os.path.join(ROOT, "ml", "results"))
    ap.add_argument("--header", default=os.path.join(ROOT, "firmware", "App", "Model", "model_data.h"))
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--no-export", action="store_true", help="evaluate only, keep the current model_data.h")
    args = ap.parse_args()

    train_w, test_w, rec_log = dataset.build(args.data)
    synthetic = any("SYNTHETIC" in (s.get("notes") or "").upper() for s in dataset.read_sessions(args.data).values())
    Xtr = extract_many([w.x for w in train_w])
    ytr = np.array([w.label for w in train_w], dtype=int)
    gtr = np.array([w.session for w in train_w])
    Xte = extract_many([w.x for w in test_w])
    yte = np.array([w.label for w in test_w], dtype=int)
    ntr = np.bincount(ytr, minlength=4) if len(ytr) else np.zeros(4, int)
    nte = np.bincount(yte, minlength=4) if len(yte) else np.zeros(4, int)
    print("training windows per class:", dict(zip(CLASSES, ntr.tolist())))
    print("test windows per class:    ", dict(zip(CLASSES, nte.tolist())))
    problems = [f"{c}: {ntr[i]} training windows (< {MIN_TRAIN})" for i, c in enumerate(CLASSES) if ntr[i] < MIN_TRAIN]
    problems += [f"{c}: {nte[i]} test windows (< {MIN_TEST})" for i, c in enumerate(CLASSES) if nte[i] < MIN_TEST]
    if (ntr == 0).any() or (nte == 0).any():
        sys.exit("every class needs training and test windows: " + "; ".join(problems))

    # --- model selection: leave-one-session-out on the training sessions ---------------
    sessions = sorted(set(gtr))
    cv = []
    for hidden, alpha in itertools.product(GRID_HIDDEN, GRID_ALPHA):
        scores = []
        if len(sessions) >= 2:
            for s in sessions:
                m = gtr != s
                if len(set(ytr[m])) < 4:
                    continue
                sc, mlp = fit(Xtr[m], ytr[m], hidden, alpha, args.seed)
                p = forward_f32(sc, mlp, Xtr[~m]).argmax(1)
                scores.append(f1_score(ytr[~m], p, average="macro", labels=range(4), zero_division=0))
        cv.append({"hidden": list(hidden), "alpha": alpha, "cv_macro_f1": float(np.mean(scores)) if scores else None})
        print(f"  hidden={hidden!s:9} alpha={alpha:<7g} LOSO macro-F1 = {cv[-1]['cv_macro_f1']}")
    best = max(cv, key=lambda r: (r["cv_macro_f1"] or 0, -sum(r["hidden"])))
    hidden, alpha = tuple(best["hidden"]), best["alpha"]
    print(f"selected hidden={hidden} alpha={alpha}")

    # --- final model and baseline -------------------------------------------------------
    scaler, mlp = fit(Xtr, ytr, hidden, alpha, args.seed)
    p_te = forward_f32(scaler, mlp, Xte)
    yhat = p_te.argmax(1)
    th = fit_baseline(Xtr, ytr)
    ybase = baseline_predict(Xte, th)
    r_mlp, r_base = report(yte, yhat), report(yte, ybase)
    r_train = report(ytr, forward_f32(scaler, mlp, Xtr).argmax(1))
    print(f"TEST  MLP accuracy {r_mlp['accuracy']:.3f}  macro-F1 {r_mlp['macro_f1']:.3f}")
    print(f"TEST  baseline accuracy {r_base['accuracy']:.3f}  macro-F1 {r_base['macro_f1']:.3f}")

    errors = [{"file": os.path.relpath(w.path, args.data).replace("\\", "/"), "start_s": round(w.start / 50, 2),
               "true": CLASSES[w.label], "pred": CLASSES[int(yhat[i])], "confidence": round(float(p_te[i].max()), 3)}
              for i, w in enumerate(test_w) if yhat[i] != w.label]

    # --- reference windows for the self-tests: the first two test windows of each class ---
    tests = []
    for c in range(4):
        for i in np.flatnonzero(yte == c)[:2]:
            tests.append({"x": test_w[i].x, "f": Xte[i], "p": p_te[i], "cls": int(yhat[i]), "base": int(ybase[i])})

    n_params = sum(W.size + b.size for W, b in zip(mlp.coefs_, mlp.intercepts_))
    digest = hashlib.sha1(b"".join(np.ascontiguousarray(a, dtype=np.float32).tobytes()
                                   for a in mlp.coefs_ + mlp.intercepts_)).hexdigest()[:8]
    model_id = f"mlp{'-'.join(map(str, hidden))}-{digest}" + ("-SYNTH" if synthetic else "")
    meta = {"model_id": model_id, "trained": datetime.datetime.now().isoformat(timespec="seconds"),
            "sklearn": sklearn.__version__, "numpy": np.__version__, "hidden": list(hidden), "alpha": alpha,
            "params": int(n_params), "synthetic": synthetic, "data": os.path.relpath(args.data, ROOT).replace("\\", "/")}

    # --- write results -----------------------------------------------------------------
    os.makedirs(args.results, exist_ok=True)
    out = {"meta": meta, "train_windows": dict(zip(CLASSES, ntr.tolist())), "test_windows": dict(zip(CLASSES, nte.tolist())),
           "sample_problems": problems, "cv": cv, "mlp_test": r_mlp, "baseline_test": r_base, "mlp_train": r_train,
           "baseline_thresholds": th, "errors": errors, "recordings": rec_log, "features": FEATURE_NAMES,
           "sample_columns": SAMPLE_COLUMNS, "window": {"length": WIN_LEN, "fs_hz": 50, "train_hop": dataset.TRAIN_HOP,
                                                        "test_hop": dataset.TEST_HOP}}
    json.dump(out, open(os.path.join(args.results, "metrics.json"), "w"), indent=2)
    json.dump({"scaler_mean": scaler.mean_.tolist(), "scaler_scale": scaler.scale_.tolist(),
               "weights": [W.tolist() for W in mlp.coefs_], "biases": [b.tolist() for b in mlp.intercepts_],
               "classes": CLASSES, "features": FEATURE_NAMES, "meta": meta},
              open(os.path.join(args.results, "model.json"), "w"))
    with open(os.path.join(args.results, "results.md"), "w", encoding="utf-8") as f:
        if synthetic:
            f.write("> **SYNTHETIC SMOKE-TEST DATA.** These numbers describe `ml/synth.py`, not the RT-Spark. "
                    "Do not report them.\n\n")
        f.write(f"# Model results ({model_id})\n\nTrained {meta['trained']} with scikit-learn {meta['sklearn']}, "
                f"{n_params} parameters, hidden layers {list(hidden)}, L2 alpha {alpha}.\n\n")
        f.write("## Windows\n\n| class | train | test |\n|---|---|---|\n")
        f.write("".join(f"| {c} | {ntr[i]} | {nte[i]} |\n" for i, c in enumerate(CLASSES)))
        if problems:
            f.write("\n**Below the lab minimum:** " + "; ".join(problems) + "\n")
        f.write("\n## Model selection (leave-one-session-out on training sessions)\n\n| hidden | alpha | macro-F1 |\n|---|---|---|\n")
        f.write("".join(f"| {r['hidden']} | {r['alpha']} | {r['cv_macro_f1'] if r['cv_macro_f1'] is None else round(r['cv_macro_f1'], 3)} |\n" for r in cv))
        f.write(f"\n## Held-out test sessions: MLP\n\nAccuracy {r_mlp['accuracy']:.3f}, macro-F1 {r_mlp['macro_f1']:.3f}\n\n")
        f.write(md_confusion(r_mlp["confusion"]) + "\n" + md_per_class(r_mlp))
        f.write(f"\n## Held-out test sessions: threshold baseline\n\nAccuracy {r_base['accuracy']:.3f}, macro-F1 {r_base['macro_f1']:.3f}. "
                f"Thresholds: {json.dumps({k: round(v, 4) for k, v in th.items()})}\n\n")
        f.write(md_confusion(r_base["confusion"]) + "\n" + md_per_class(r_base))
        f.write(f"\n## Misclassified test windows ({len(errors)})\n\n| file | start (s) | true | predicted | confidence |\n|---|---|---|---|---|\n")
        f.write("".join(f"| {e['file']} | {e['start_s']} | {e['true']} | {e['pred']} | {e['confidence']} |\n" for e in errors))
        f.write("\n## Recordings\n\n| file | split | label | samples | excluded rows | gaps | windows |\n|---|---|---|---|---|---|---|\n")
        f.write("".join(f"| {r['file']} | {r['split']} | {r['label']} | {r['samples']} | {r['excluded_rows']} | {r['seq_gaps']} | {r['windows']} |\n" for r in rec_log))
    print("results written to", args.results)

    if not args.no_export:
        export_header(args.header, scaler, mlp, th, tests, model_id, synthetic, meta)
        print("exported", args.header, ("(PLACEHOLDER: synthetic data)" if synthetic else ""))


if __name__ == "__main__":
    main()
