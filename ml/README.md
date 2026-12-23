# Model pipeline

| File | Purpose |
|---|---|
| `features.py` | 16 window features: a line-by-line mirror of `firmware/App/Model/features.c` |
| `dataset.py` | loads board recordings, cleans them, splits by session, cuts windows |
| `train.py` | model selection (leave-one-session-out), final MLP, threshold baseline, metrics, C export |
| `synth.py` | SYNTHETIC recordings for a pipeline smoke test only (exported model is flagged as a placeholder) |
| `results/` | `results.md`, `metrics.json`, `model.json` of the last run (`results/synthetic/` = smoke test) |

Model: standardised features -> MLP (ReLU hidden layers chosen from 16, 24-12 and 32-16; L2 alpha
chosen by cross-validation) -> softmax over RESTING, LID_OPEN, CARRIED, KNOCKED. Minority classes are
oversampled in training. Exported as float32 weights, about 0.4-1.2 k parameters (2-5 KB of flash).
