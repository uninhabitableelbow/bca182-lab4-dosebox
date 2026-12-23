> **SYNTHETIC SMOKE-TEST DATA.** These numbers describe `ml/synth.py`, not the RT-Spark. Do not report them.

# Model results (mlp16-847a3fa6-SYNTH)

Trained 2026-12-22T01:53:24 with scikit-learn 1.10.0, 340 parameters, hidden layers [16], L2 alpha 0.0001.

## Windows

| class | train | test |
|---|---|---|
| RESTING | 460 | 58 |
| LID_OPEN | 460 | 58 |
| CARRIED | 460 | 58 |
| KNOCKED | 332 | 33 |

## Model selection (leave-one-session-out on training sessions)

| hidden | alpha | macro-F1 |
|---|---|---|
| [16] | 0.0001 | 1.0 |
| [16] | 0.001 | 1.0 |
| [16] | 0.01 | 1.0 |
| [24, 12] | 0.0001 | 1.0 |
| [24, 12] | 0.001 | 1.0 |
| [24, 12] | 0.01 | 1.0 |
| [32, 16] | 0.0001 | 1.0 |
| [32, 16] | 0.001 | 1.0 |
| [32, 16] | 0.01 | 1.0 |

## Held-out test sessions: MLP

Accuracy 1.000, macro-F1 1.000

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 58 | 0 | 0 | 0 |
| **LID_OPEN** | 0 | 58 | 0 | 0 |
| **CARRIED** | 0 | 0 | 58 | 0 |
| **KNOCKED** | 0 | 0 | 0 | 33 |

| class | precision | recall | F1 | test windows |
|---|---|---|---|---|
| RESTING | 1.000 | 1.000 | 1.000 | 58 |
| LID_OPEN | 1.000 | 1.000 | 1.000 | 58 |
| CARRIED | 1.000 | 1.000 | 1.000 | 58 |
| KNOCKED | 1.000 | 1.000 | 1.000 | 33 |

## Held-out test sessions: threshold baseline

Accuracy 0.981, macro-F1 0.976. Thresholds: {"jerk_knock": 9.5555, "az_lid": 0.9687, "gstd_carry": 0.0365, "astd_carry": 0.0}

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 58 | 0 | 0 | 0 |
| **LID_OPEN** | 0 | 58 | 0 | 0 |
| **CARRIED** | 0 | 0 | 57 | 1 |
| **KNOCKED** | 0 | 0 | 3 | 30 |

| class | precision | recall | F1 | test windows |
|---|---|---|---|---|
| RESTING | 1.000 | 1.000 | 1.000 | 58 |
| LID_OPEN | 1.000 | 1.000 | 1.000 | 58 |
| CARRIED | 0.950 | 0.983 | 0.966 | 58 |
| KNOCKED | 0.968 | 0.909 | 0.938 | 33 |

## Misclassified test windows (0)

| file | start (s) | true | predicted | confidence |
|---|---|---|---|---|

## Recordings

| file | split | label | samples | excluded rows | gaps | windows |
|---|---|---|---|---|---|---|
| raw/syn01/CARRIED__t1.csv | train | CARRIED | 3000 | 0 | 0 | 115 |
| raw/syn01/KNOCKED__t1.csv | train | KNOCKED | 3000 | 0 | 0 | 88 |
| raw/syn01/LID_OPEN__t1.csv | train | LID_OPEN | 3000 | 0 | 0 | 115 |
| raw/syn01/RESTING__t1.csv | train | RESTING | 3000 | 0 | 0 | 115 |
| raw/syn02/CARRIED__t1.csv | train | CARRIED | 3000 | 0 | 0 | 115 |
| raw/syn02/KNOCKED__t1.csv | train | KNOCKED | 3000 | 0 | 0 | 83 |
| raw/syn02/LID_OPEN__t1.csv | train | LID_OPEN | 3000 | 0 | 0 | 115 |
| raw/syn02/RESTING__t1.csv | train | RESTING | 3000 | 0 | 0 | 115 |
| raw/syn03/CARRIED__t1.csv | train | CARRIED | 3000 | 0 | 0 | 115 |
| raw/syn03/KNOCKED__t1.csv | train | KNOCKED | 3000 | 0 | 0 | 78 |
| raw/syn03/LID_OPEN__t1.csv | train | LID_OPEN | 3000 | 0 | 0 | 115 |
| raw/syn03/RESTING__t1.csv | train | RESTING | 3000 | 0 | 0 | 115 |
| raw/syn04/CARRIED__t1.csv | train | CARRIED | 3000 | 0 | 0 | 115 |
| raw/syn04/KNOCKED__t1.csv | train | KNOCKED | 3000 | 0 | 0 | 83 |
| raw/syn04/LID_OPEN__t1.csv | train | LID_OPEN | 3000 | 0 | 0 | 115 |
| raw/syn04/RESTING__t1.csv | train | RESTING | 3000 | 0 | 0 | 115 |
| raw/syn05/CARRIED__t1.csv | test | CARRIED | 3000 | 0 | 0 | 29 |
| raw/syn05/KNOCKED__t1.csv | test | KNOCKED | 3000 | 0 | 0 | 15 |
| raw/syn05/LID_OPEN__t1.csv | test | LID_OPEN | 3000 | 0 | 0 | 29 |
| raw/syn05/RESTING__t1.csv | test | RESTING | 3000 | 0 | 0 | 29 |
| raw/syn06/CARRIED__t1.csv | test | CARRIED | 3000 | 0 | 0 | 29 |
| raw/syn06/KNOCKED__t1.csv | test | KNOCKED | 3000 | 0 | 0 | 18 |
| raw/syn06/LID_OPEN__t1.csv | test | LID_OPEN | 3000 | 0 | 0 | 29 |
| raw/syn06/RESTING__t1.csv | test | RESTING | 3000 | 0 | 0 | 29 |
