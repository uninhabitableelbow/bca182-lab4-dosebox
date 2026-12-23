# Data-collection protocol (reproducible)

All training and test data come from the RT-Spark's own sensors, streamed by the Lab 4 firmware in
capture mode. A phone may be used to film a session for labelling notes. Its readings are never used as
data.

## Set-up

| Item | Value |
|---|---|
| Mounting | RT-Spark taped flat on top of the pill-organizer **lid**, LCD up. The USB-C (ST-LINK) side points away from the hinge. Write down the board axis that is parallel to the hinge. |
| Sampling | 50 Hz IMU (+-8 g, +-2000 dps, 20 Hz DLPF); AP3216C light/proximity at 10 Hz, held between updates |
| Units | acceleration in g (gravity included), rotation in rad/s (gyro bias removed at boot), light in lux, proximity raw 0..1023 |
| Window | 2.0 s (100 samples). Training hop 0.5 s; test windows do not overlap |
| Recording | `tools/capture.py`, 70 s per recording. The first and last 0.5 s and any sequence gap are dropped automatically |
| Files | `data/raw/<session>/<LABEL>__<trial>.csv` + `.json` metadata; `data/sessions.csv` |

## Label definitions

| Label | Perform | Do not include |
|---|---|---|
| `RESTING` | Box closed on a table, shelf or in a drawer. Vary the surface and the room light. Include people walking past and someone touching the table nearby. | lifting the box |
| `LID_OPEN` | Open the lid (60-180 degrees), take or touch pills in different compartments, put pills back, hold the lid open by hand. The hand approaches the sensor. | carrying the box with the lid open |
| `CARRIED` | Pick the box up and walk with it (room to room, up and down steps), hold it while standing, hand it to someone. | swinging it hard (that is a knock) |
| `KNOCKED` | One impact about every 3 s: bump the box with a hand, tap it onto the table, tip it over, drop it from 10 cm or less onto a towel. | anything that could break the board or the USB connector |

Safety: never drop the board from more than 10 cm or onto a hard floor. The KNOCKED recordings are safely
simulated events, done over a soft surface with the USB cable slack.

## Session plan (minimum)

A **session** is one sitting: one day, place and person. The split is per session, so windows from one
trial can never be on both sides (`ml/train.py` enforces it).

| Session | Split | Variation to include |
|---|---|---|
| s01 | train | participant P1, desk, daylight |
| s02 | train | participant P1, kitchen table, evening lamp |
| s03 | train | participant P2, different box hand position |
| s04 | train | participant P2, shelf/drawer, dim light |
| s05 | test | participant P3 (not seen in training), new room |
| s06 | test | participant P1, another day, different light |
| s07+ | trial | final product trials (`tools/trials.py`), never trained on |

Record one 70 s file per label per session (`--trial t1`, add `t2` for more data):

```powershell
python tools/capture.py --port COM5 --session s01 --split train --label RESTING  --participant P1 --location desk
python tools/capture.py --port COM5 --session s01 --split train --label LID_OPEN --participant P1 --location desk
python tools/capture.py --port COM5 --session s01 --split train --label CARRIED  --participant P1 --location desk
python tools/capture.py --port COM5 --session s01 --split train --label KNOCKED  --participant P1 --location desk
```

Expected counts per session: about 134 training windows per continuous class per 70 s, or 33 test
windows. KNOCKED gives 5 windows per impact in training and 1 per impact in testing, so roughly 100 and
20. Four training sessions and two test sessions comfortably exceed the lab minimum of 30 training and
10 test windows per class.

## Cleaning (automatic, reported in ml/results/results.md)

- Rows with the IMU-failure flag, or with values that are not numbers, are excluded and counted per file.
- A sequence gap (dropped samples) splits a recording. No window spans a gap.
- Light/proximity samples flagged invalid keep the previous valid value (sample-and-hold, as on the board).
- KNOCKED windows are cut around detected impacts (jerk > 4 g/s). Parts of a KNOCKED recording without an
  impact are not used, because their label would be wrong.

## Privacy

Participants are recorded as codes (P1, P2...). The data contain motion, light and proximity only:
no images, audio or location. Do not put names in `--notes`.
