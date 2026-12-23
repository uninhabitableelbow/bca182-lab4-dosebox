# Model results (mlp16-1f2ed746)

Trained 2026-12-23T07:21:06 with scikit-learn 1.10.0, 340 parameters, hidden layers [16], L2 alpha 1.0.

## Windows

| class | train | test |
|---|---|---|
| RESTING | 270 | 34 |
| LID_OPEN | 270 | 34 |
| CARRIED | 270 | 34 |
| KNOCKED | 297 | 30 |

## Model selection (leave-one-session-out on training sessions)

| hidden | alpha | macro-F1 |
|---|---|---|
| [16] | 0.0001 | 0.606 |
| [16] | 0.001 | 0.606 |
| [16] | 0.01 | 0.604 |
| [16] | 0.1 | 0.627 |
| [16] | 1.0 | 0.685 |
| [24, 12] | 0.0001 | 0.613 |
| [24, 12] | 0.001 | 0.611 |
| [24, 12] | 0.01 | 0.61 |
| [24, 12] | 0.1 | 0.577 |
| [24, 12] | 1.0 | 0.681 |
| [32, 16] | 0.0001 | 0.653 |
| [32, 16] | 0.001 | 0.65 |
| [32, 16] | 0.01 | 0.644 |
| [32, 16] | 0.1 | 0.631 |
| [32, 16] | 1.0 | 0.683 |

## Held-out test sessions: MLP

Accuracy 0.841, macro-F1 0.837

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 34 | 0 | 0 | 0 |
| **LID_OPEN** | 7 | 22 | 0 | 5 |
| **CARRIED** | 3 | 3 | 26 | 2 |
| **KNOCKED** | 0 | 0 | 1 | 29 |

| class | precision | recall | F1 | test windows |
|---|---|---|---|---|
| RESTING | 0.773 | 1.000 | 0.872 | 34 |
| LID_OPEN | 0.880 | 0.647 | 0.746 | 34 |
| CARRIED | 0.963 | 0.765 | 0.852 | 34 |
| KNOCKED | 0.806 | 0.967 | 0.879 | 30 |

## Held-out test sessions: threshold baseline

Accuracy 0.735, macro-F1 0.722. Thresholds: {"jerk_knock": 15.9873, "az_lid": 0.935, "gstd_carry": 0.043, "astd_carry": 0.0131}

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 34 | 0 | 0 | 0 |
| **LID_OPEN** | 6 | 14 | 3 | 11 |
| **CARRIED** | 2 | 0 | 26 | 6 |
| **KNOCKED** | 0 | 7 | 0 | 23 |

| class | precision | recall | F1 | test windows |
|---|---|---|---|---|
| RESTING | 0.810 | 1.000 | 0.895 | 34 |
| LID_OPEN | 0.667 | 0.412 | 0.509 | 34 |
| CARRIED | 0.897 | 0.765 | 0.825 | 34 |
| KNOCKED | 0.575 | 0.767 | 0.657 | 30 |

## Misclassified test windows (21)

| file | start (s) | true | predicted | confidence |
|---|---|---|---|---|
| raw/s03/CARRIED__t1.csv | 20.5 | CARRIED | KNOCKED | 0.654 |
| raw/s03/CARRIED__t1.csv | 22.5 | CARRIED | RESTING | 0.885 |
| raw/s03/CARRIED__t1.csv | 26.5 | CARRIED | KNOCKED | 0.562 |
| raw/s03/CARRIED__t1.csv | 46.5 | CARRIED | LID_OPEN | 0.567 |
| raw/s03/CARRIED__t1.csv | 48.5 | CARRIED | RESTING | 0.453 |
| raw/s03/CARRIED__t1.csv | 50.5 | CARRIED | RESTING | 0.833 |
| raw/s03/CARRIED__t1.csv | 52.5 | CARRIED | LID_OPEN | 0.554 |
| raw/s03/CARRIED__t1.csv | 66.5 | CARRIED | LID_OPEN | 0.588 |
| raw/s03/KNOCKED__t1.csv | 61.58 | KNOCKED | CARRIED | 0.719 |
| raw/s03/LID_OPEN__t1.csv | 2.5 | LID_OPEN | KNOCKED | 0.948 |
| raw/s03/LID_OPEN__t1.csv | 14.5 | LID_OPEN | RESTING | 0.759 |
| raw/s03/LID_OPEN__t1.csv | 16.5 | LID_OPEN | KNOCKED | 1.0 |
| raw/s03/LID_OPEN__t1.csv | 18.5 | LID_OPEN | KNOCKED | 0.581 |
| raw/s03/LID_OPEN__t1.csv | 24.5 | LID_OPEN | KNOCKED | 0.407 |
| raw/s03/LID_OPEN__t1.csv | 34.5 | LID_OPEN | KNOCKED | 0.719 |
| raw/s03/LID_OPEN__t1.csv | 36.5 | LID_OPEN | RESTING | 0.779 |
| raw/s03/LID_OPEN__t1.csv | 46.5 | LID_OPEN | RESTING | 0.755 |
| raw/s03/LID_OPEN__t1.csv | 48.5 | LID_OPEN | RESTING | 0.873 |
| raw/s03/LID_OPEN__t1.csv | 50.5 | LID_OPEN | RESTING | 0.875 |
| raw/s03/LID_OPEN__t1.csv | 52.5 | LID_OPEN | RESTING | 0.576 |
| raw/s03/LID_OPEN__t1.csv | 66.5 | LID_OPEN | RESTING | 0.794 |

## Recordings

| file | split | label | samples | excluded rows | gaps | windows |
|---|---|---|---|---|---|---|
| raw/s01/CARRIED__t1.csv | train | CARRIED | 3502 | 0 | 0 | 135 |
| raw/s01/KNOCKED__t1.csv | train | KNOCKED | 3509 | 0 | 0 | 135 |
| raw/s01/LID_OPEN__t1.csv | train | LID_OPEN | 3507 | 0 | 0 | 135 |
| raw/s01/RESTING__t1.csv | train | RESTING | 3505 | 0 | 0 | 135 |
| raw/s02/CARRIED__t1.csv | train | CARRIED | 3505 | 0 | 0 | 135 |
| raw/s02/KNOCKED__t1.csv | train | KNOCKED | 3502 | 0 | 0 | 162 |
| raw/s02/LID_OPEN__t1.csv | train | LID_OPEN | 3500 | 0 | 0 | 135 |
| raw/s02/RESTING__t1.csv | train | RESTING | 3509 | 0 | 0 | 135 |
| raw/s03/CARRIED__t1.csv | test | CARRIED | 3502 | 0 | 0 | 34 |
| raw/s03/KNOCKED__t1.csv | test | KNOCKED | 3501 | 0 | 0 | 30 |
| raw/s03/LID_OPEN__t1.csv | test | LID_OPEN | 3506 | 0 | 0 | 34 |
| raw/s03/RESTING__t1.csv | test | RESTING | 3509 | 0 | 0 | 34 |
