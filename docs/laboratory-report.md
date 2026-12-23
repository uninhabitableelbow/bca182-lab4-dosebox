# BCA182 Laboratory Activity 4: Design and Development of an Edge AI Consumer Product

**DoseBox: an edge-AI pill-organizer companion on the RT-Thread RT-Spark**

| | |
|---|---|
| Name | Kevin Christian B. Villareal |
| Subject/Section | BCA182 / B187 |
| Date | 2026-12-23 |
| Repository | https://github.com/uninhabitableelbow/bca182-lab4-dosebox |

> Every measurement in this report was taken on my RT-Spark board. The logs and CSV files they come
> from are in `docs/evidence/` and `ml/results/`. Where a target was not met, the report says so.

---

## 1. Consumer product concept and design

### 1.1 Problem, user and goal

Many older adults and people with a long-term illness keep their pills in a weekly organizer at home.
The box can't tell them if they already took today's dose. So they guess. Some doses get missed and some
get taken twice, which is worse. Knocking the box over can also mix up the pills. Heat and humidity are
common in Iligan and can damage some medicines.

**DoseBox** is a small device that sits on the lid of the organizer. It works out how the box is being
handled: resting, lid open, carried or knocked. It checks this against a dose schedule on its own clock.
It is designed to log doses, warn before a double dose and remind the user when a dose is due. It also
flags knocks and bad storage conditions. Everything runs on the board so it doesn't need Internet. Wi-Fi
is only an optional extra for a caregiver. The goal is fewer missed and double doses without making the
user press a button each time.

### 1.2 Alternatives considered

| Idea | Why not chosen |
|---|---|
| Context-aware study desk (posture/light/noise) | Mostly threshold problems (light level, temperature); little need for a trained model, and "good posture" is hard to label from a board lying on a desk. |
| Laundry-machine imbalance/finish detector | Needs the board on a running washing machine (water, vibration, mains). It cannot be tested safely and often enough in a dormitory. |
| **Pill-organizer handling monitor (chosen)** | Real, measurable everyday problem. The handling states are physically distinct but not separable by one threshold (lid open vs. carried vs. knocked), so a trained model adds value. Uses the IMU, light/proximity, temperature/humidity, RTC and storage meaningfully, and is safe to test. |

### 1.3 Classification states

| State | Definition (what the person does) | Main evidence |
|---|---|---|
| `RESTING` | box closed and still | gravity on the board's Z axis, no rotation, low variance |
| `LID_OPEN` | lid open (60-180 degrees), hand taking/touching pills | gravity moved to the Y axis (tilt), small hand motion, proximity rises, light changes |
| `CARRIED` | box lifted and carried | 1-3 Hz periodic acceleration (gait), rotation, lid closed |
| `KNOCKED` | bump, tip-over or drop of 10 cm or less | short high-jerk impact, 5-12 Hz energy |

The product decision layer adds no new classes. It uses the RTC schedule: a `LID_OPEN` inside a dose
window logs the dose, and a `LID_OPEN` within 4 h of a logged dose triggers the double-dose warning.

### 1.4 Block diagram

```
          +--------------------------------- RT-Spark (STM32F407ZGT6, 168 MHz, FreeRTOS) ---------------------------------+
 lid  --> | ICM20608 (I2C2) --+                                                                                           |
 motion   | AP3216C  (I2C2) --+--> sensor task 50 Hz --> window ring --> infer task: features -> MLP / baseline           |
 light/   |                                                      |          -> smoothing -> dose logic (RTC schedule)     |
 hand     | AHT10 (I2C3) --> env task (storage check, reminders) |                     |             |                    |
          | RTC (LSE) + backup registers (dose times)            v                     v             v                    |
 user --> | 4 keys, IR receiver --------------------------> ui task: LCD, RGB matrix, LEDs, buzzer   logger task -> W25Q  |
          | console (USART1) <-> PC tools (capture, trials, evidence)                               net task -> RW007     |
          +------------------------------------------------------------------------------------------------------- Wi-Fi -+
```

### 1.5 Component-to-function matrix

Role key: **P** primary sensing, **C** context sensing, **U** user interaction, **L** logging/communication,
**D** diagnostic/service. The "Verified" column is filled from the board audit (section 2).

| Component | Interface (pins) | Role | Function in DoseBox | Verified on my board |
|---|---|---|---|---|
| ICM20608 6-axis IMU | soft I2C2 PF1/PF0, 0x68 | P | accel/gyro features for all four states; die temperature in diagnostics | yes: WHO_AM_I 0xAF, [-0.03 -0.06 1.02] g at rest |
| AP3216C light/proximity/IR | soft I2C2, 0x1E | P | proximity (hand near the lid) and light-change features | yes, after a driver fix (2.4): 0-20 lux indoors, proximity up to 217 with a hand |
| AHT10/AHT21 temp/humidity | soft I2C3 PE0/PE1, 0x38 | C | storage-condition warning (default > 30 C or > 80 % RH for 5 min) | yes: AHT2x, 29-32 C, 73-79 % RH; the storage warning fired (room above 30 C) |
| ST7789 1.3" LCD 240x240 | FSMC NE3, 8-bit, A18 = D/C | U | state, confidence, next/last dose, environment, alerts; diagnostics pages | **no: screen stays white**, hardware fault suspected (2.5) |
| 19 x WS2812B RGB matrix | TIM3_CH2 PA7 + DMA1 S5, EN PF2 | U | glanceable colour status (green / blue / purple / amber / red) | yes: green (resting) and amber seen |
| LED red / blue | PF12 / PF11 | U, D | red = alert or sensor fault; blue = heartbeat (scheduler alive) | not tested separately |
| Buzzer | PB0 | U | dose logged, reminder and alarm patterns | yes; volume set by PWM on TIM8_CH2N (2.4) |
| 4 keys | PC5, PC1, PC0, PC4 | U | acknowledge, page, manual dose, diagnostics | not tested |
| IR receiver / IR LED | PF8 / PB1 (TIM1_CH3N 38 kHz) | U, D | any NEC remote acknowledges alerts (accessibility); TX->RX loopback test | not tested |
| RTC + LSE 32.768 kHz | internal | L | timestamps, dose schedule in battery-backed registers | yes: LSE; time kept across resets, lost on power loss (no coin cell fitted) |
| W25Q64/128 SPI flash | SPI2, CS PB12 | L | persistent event log (256 KB ring at the end of the chip) | yes: JEDEC EF4017 (W25Q64, 8 MB); records survive resets (next record #1496) |
| microSD (TF) | SDIO PC8/PC12/PD2 | D | presence and read test in diagnostics (the log does not depend on it) | probe runs, no card available ("no card, err 0x4") |
| RW007 Wi-Fi | SPI2, CS PF10, INT PG11, RST PG15 | L, D | optional MQTT event upload; status, RSSI and scan in diagnostics | yes: firmware RW007_2.1.0, MAC read; no network configured (offline product) |
| ES8388 audio codec | I2C2 0x10 (+ I2S) | D | answers the I2C scan; not used by the product (no audio feature) | not used |
| USB-UART (ST-LINK VCP) | USART1 PA9/PA10 | L, D | console, capture stream, evidence logs | yes; occasional stalls (2.4) |
| CAN, RS485, USB OTG, expansion headers | - | - | no module attached on my kit: exception (section 2.3) | |

### 1.6 Acceptance criteria and measurement plan

The targets were set before testing. The last column is the measured result (section 5).

| ID | Expected behaviour | Error that matters | Target | How measured | Result |
|---|---|---|---|---|---|
| AC1 | correct state on held-out sessions | `LID_OPEN` missed (dose not logged) or `RESTING` reported as `LID_OPEN` (false dose) | macro-F1 >= 0.85; `LID_OPEN` recall >= 0.90 | `ml/train.py` held-out sessions | **not met**: macro-F1 0.837, `LID_OPEN` recall 0.647 |
| AC2 | product trials | as AC1 | >= 18/20 per state | `tools/trials.py`, 20 trials per state | **not met**: 20 / 9 / 10 / 4 of 20 |
| AC3 | false alarms at rest | knock/double-dose alert with nobody touching the box | 0 in 15 min | soak test | **met**: 0 in 15 min |
| AC4 | fast feedback | user waits for the box | median sample-to-feedback <= 1.5 s | `stats`, `tools/trials.py` delay | partly: 17.5 ms from sample to output; 2.6 s median from action to a confirmed state |
| AC5 | inference fits the MCU | none | p95 inference < 5 ms; flash < 50 %; heap minimum > 4 KB | `bench 100`, `mem`, `tasks` | **met**: p95 0.50 ms; flash 18.2 %; heap minimum 16,816 B |
| AC6 | works offline | decision depends on the network | identical behaviour with Wi-Fi off for 5 min | `tools/evidence.py offline` | partly: 5 min offline with the box at rest; no Wi-Fi network was configured, so there was no online run to compare with |
| AC7 | fails safe | invalid data shown as a prediction | sensor fault shown, no prediction, UI responsive | `fault imu`, `fault als`, `fault flash`, `fault hang` | mostly met: all four faults were detected and the board recovered from each; during the IMU fault the `status` command still displayed the last prediction (5, T6) |

### 1.7 Risks: privacy, accessibility and safety

- **Privacy.** Dose times are personal health data. They stay on the device unless Wi-Fi upload is set
  up. Uploads use a device code and never a name. The training data only has motion, light and proximity
  with participant codes. Wi-Fi passwords stay in a file that git ignores.
- **Accessibility.** Alerts are designed to use LCD text, matrix colour and buzzer sounds together. Any
  IR remote button should clear an alert, which may help people who struggle with the small keys. Holding
  RIGHT logs a dose by hand if the sensors miss it. Colour alone is hard for colour-blind users so the
  LCD text backs it up. On my board the LCD doesn't work, so that backup is missing.
- **Safety.** DoseBox is an **experimental prototype and not a medical device**. Nobody should rely on it
  for medicine decisions. A wrong "already taken" warning could cause a missed dose. That is why the
  warning shows the time, so the user can check the compartment. The model may fail on other boxes or
  with people it wasn't trained on. The knock data came from bumps and drops of 10 cm or less onto a soft
  surface.

---

## 2. Board bring-up and hardware diagnostics

### 2.1 Board and toolchain

| Item | Value |
|---|---|
| Board | RT-Thread RT-Spark (星火 1 号), revision not recorded (no marking seen on the front), STM32F407ZGT6 (1 MB flash, 128 KB SRAM + 64 KB CCM) |
| Clock | HSE 8 MHz -> PLL M4 N168 P2 Q7: 168 MHz SYSCLK, 42/84 MHz APB1/APB2, 48 MHz SDIO; LSE 32.768 kHz RTC. If the HSE does not start, the firmware falls back to the HSI with the same 168 MHz |
| PlatformIO | Core 6.2.0, `platform = ststm32@20.0.0`, `framework = stm32cube`, `board = rt_spark` (custom manifest `boards/rt_spark.json`) |
| Compiler | arm-none-eabi-gcc 7.2.1 20170904 (from `bench`), `-O2`, FPU fpv4-sp-d16 hard-float |
| RTOS | FreeRTOS 10.3.1 (CubeMX middleware, ARM_CM4F port, heap_4 in CCM), CMSIS-RTOS v2 wrapper for start-up only |
| Upload | the PC had no driver for the ST-LINK debug interface, so `pio run -t upload` (OpenOCD) failed. Every build was flashed by copying `firmware.bin` to the ST-LINK's USB drive (`RT-SPARK`), the board's drag-and-drop programming |

The boot log shows `boot: uart ok (clock: HSE)`, each module's start-up line and `console ready`. The task
list (`docs/evidence/bench_selftest_mem.log`) shows the scheduler running 12 tasks (4.1).

### 2.2 Live sensor and module tests

| Component | Test | Expected | Observed |
|---|---|---|---|
| ICM20608 | boot log, `status` | WHO_AM_I 0xAF, about [0, 0, 1] g at rest, gyro < 0.01 rad/s | WHO_AM_I 0xAF; [-0.025 -0.062 1.024] g; gyro [0.000 0.000 -0.001] rad/s |
| AP3216C | capture mode, hand near the lid | light changes, proximity rises | 0 lux in a dark room, 7-20 lux at the desk; proximity 0-20 at rest, up to 217 with a hand over the sensor |
| AHT10/AHT2x | boot log, `status` | plausible room values | AHT2x at 0x38; 29.3-31.8 C, 73-79 % RH; the storage warning was logged at 07:26:56, 300 s after boot, at 31.0 C (`docs/evidence/flash-event-log.log`) |
| LCD | boot | state screen; ID 0x81B3 | **backlight on, screen stays white** (2.5) |
| RGB matrix, buzzer | product use | colours and beeps | matrix green at rest and amber on another occasion (cause not recorded); buzzer beeps for the trial cues |
| Keys, IR | diagnostics pages | key and frame shown | **not tested** (the diagnostics pages need the LCD) |
| RTC | `time ...`, reset, `status` | time kept across reset; source LSE | LSE; time kept across resets and re-flashing; lost when unplugged, because no coin cell is fitted. The capture tool sets the clock from the PC |
| W25Q flash | boot log | JEDEC ID; records survive a reset | JEDEC EF4017 (W25Q64, 8 MB); event log at 0x7C0000, next record #1496 after several resets |
| microSD | boot log | capacity, or "no card" | "no card (err 0x4)": I had no card to test with |
| RW007 Wi-Fi | boot log | firmware version | RW007_2.1.0-a7a0d089-57, MAC read; no network configured, so the product runs offline |
| Sampling interval | `stats` | late periods = 0; 50 samples per second | 0 late periods; every capture 50.0-50.1 samples/s with no sequence gaps (12 recordings, about 42,000 samples) |

### 2.3 Exceptions (absent or unused hardware)

| Interface | Reason |
|---|---|
| CAN, RS485 | only transceivers/connectors; no bus partner in the kit, so not an installed sensor |
| USB OTG | connector only; the console uses the ST-LINK virtual COM port |
| ES8388 audio codec | audio gives no benefit to this product |
| Expansion headers | no modules attached |
| LCD | installed but not working on my board (2.5): its role is covered by the matrix, buzzer and console |

### 2.4 Calibration and known issues found during bring-up

- **Gyro bias.** At first the firmware averaged the gyro for 0.5 s at boot. If the board was moving at
  that moment, the error stayed in every reading. This put a 0.53 rad/s offset in session s01 (resting
  and lid open). Now the firmware only accepts the average if the board is still (spread < 0.02 rad/s per
  axis). It also updates the bias in every still second (`icm20608_track_bias`). The training code
  removes the offset from each recording in the same way (`dataset.remove_gyro_offset`).
- **AP3216C reads.** Reading 6 bytes at once gave 0 in every low byte. Light moved in 90-lux steps and
  proximity stayed at 0. The driver now reads one register at a time like the RT-Thread driver does. All
  training data was recorded after this fix.
- **Buzzer volume.** The buzzer was too loud. It can only be on or off, so I drive it with a 20 kHz PWM
  to make it quieter (TIM8_CH2N, default 15 % duty, console `volume`).
- **ST-LINK serial link.** The serial port sometimes stopped sending data while the firmware kept
  running. Replugging the USB cable fixed it. I don't know the exact cause. The capture tool now stops
  and warns after 3 s without data. `Error_Handler()` and early faults now record where they failed and
  reset the board.
- **Accelerometer offsets** are not corrected. The model sees the same uncorrected values in training and
  in use.
- **Light sensor speed.** The AP3216C updates every ~112 ms. At 50 Hz each value repeats for 5-6 samples.
  This is the same in training and in use.

### 2.5 LCD fault (not resolved)

The backlight turns on but the screen stays white. I tried three things:

1. **FSMC driver.** The bus registers match the RT-Thread driver (BCR3 0x5081, BTR3 0x0FF03C0F,
   BWTR3 0x0FF00809). The GPIO alternate functions for D0-D7, NOE, NWE, A18 and NE3 are correct. Test
   fills of red, green and blue never appeared. The ID read returned `04 04 04`, which is the command
   byte left on the bus: the panel never drove it.
2. **Bit-banged bus.** The same pins were driven as plain GPIOs with slow timing, bypassing the FSMC.
   The ID read gave `00 00 00 00` and a red fill never appeared.
3. **Minimal test program.** A separate program contained only the LCD: RT-Thread's pins, timing and
   ST7789V3 initialisation, then a colour cycle, with no RTOS and no other drivers. The red LED blinked
   (the program ran) but the screen stayed white.

The pins match the RT-Thread schematic (CN2 FPC_LCD_24P). The settings match two published RT-Spark
projects that use this LCD. So it is probably the panel, its flex cable or its connector. **I can't prove
that yet.** A classmate's LCD works on their own board. I haven't tried a known-good firmware on my board
or my firmware on another board. Either swap would show if the fault is in the hardware or in my code.
Photo and log: `docs/evidence/lcd-*`. Test program: `tools/lcdtest/`.

---

## 3. Dataset collection and machine learning

### 3.1 Collection

The protocol is in [data-collection.md](data-collection.md). The RT-Spark was taped flat on top of a
box lid. The lid lifted off, so a strip of tape along one edge made it a hinge, as on a pill organizer.
All data come from the board's own sensors in capture mode (50 Hz), 70 s per recording.

| Session | Split | Date | Participant | Place / conditions | Recordings |
|---|---|---|---|---|---|
| s01 | train | 2026-12-23 | P1 | desk, room light (7-20 lux) | RESTING, LID_OPEN, CARRIED, KNOCKED |
| s02 | train | 2026-12-23 | P1 | bedroom, dark (0 lux) | RESTING, LID_OPEN, CARRIED, KNOCKED |
| s03 | test | 2026-12-23 | P2 (a second person, not in training) | kitchen table, room light (8-10 lux) | RESTING, LID_OPEN, CARRIED, KNOCKED |

| Class | Training windows (2 s, 0.5 s hop) | Test windows (non-overlapping) |
|---|---|---|
| RESTING | 270 | 34 |
| LID_OPEN | 270 | 34 |
| CARRIED | 270 | 34 |
| KNOCKED | 297 (cut around impacts) | 30 |

**Exclusions**: 0 rows flagged invalid and 0 sequence gaps in all 12 recordings. The first and last 0.5 s
of each recording are dropped. Four earlier recordings were discarded before training: resting and
lid open with the board not mounted on the lid, a lid-open recording in which the lid was never opened,
and a carry recording cut short by a serial stall.

### 3.2 Features and model

16 features per 2 s window, computed identically in C (`features.c`) and Python (`features.py`). The
native unit test and the on-board `selftest` check that the two agree. On the board, the largest
feature difference was 4.2e-5 and the largest probability difference 1.2e-7.

| Group | Features |
|---|---|
| Orientation | mean ax, ay, az (lid tilt) |
| Motion intensity | mean, std and range of the acceleration magnitude; mean, max and std of the rotation magnitude |
| Impact | maximum jerk (change of the acceleration magnitude x 50 Hz) |
| Spectrum | log power of the acceleration magnitude in 1-3 Hz (gait, handling) and 5-12 Hz (impacts, rattling), by DFT |
| Light/proximity | range of log(1 + lux) in the window, change of log lux across the window, mean and max proximity |

**Model**: standardisation followed by an MLP with one hidden layer of 16 ReLU units, softmax over the
four states, float32 on the FPU: 340 parameters, 1,488 B in flash (model `mlp16-1f2ed746`). The
hidden size and L2 strength (alpha = 1.0) were chosen by leave-one-session-out cross-validation on the
two training sessions (macro-F1 0.685).

**Baseline**: four ordered threshold rules on the same features (jerk -> KNOCKED, az -> LID_OPEN,
rotation/acceleration std -> CARRIED, else RESTING). The thresholds are fitted by grid search on the
training windows (jerk 16.0 g/s, az 0.935 g, gyro std 0.043 rad/s, accel std 0.013 g). It runs on the
board for every window and replaces the MLP when the light/proximity sensor fails.

**How the model was developed (honest account).** The first training run scored only 53.8 % on the
test session. It called every resting window carried. That made me look for the problem using **the two
training sessions only** (train on one and validate on the other). I found three causes:

1. the gyro offset in s01 (2.4). The model had learned that "0.5 rad/s means resting".
2. the feature "mean log lux". It described the room and not the action, since s02 was dark. Dropping it
   raised the cross-session macro-F1 from 0.31 to 0.66-0.70. I replaced it with the light range inside
   each window, which should depend less on the room.
3. a bug in `train.py`. Cross-validation only ran with three or more training sessions. I had two, so no
   model selection happened. I also widened the L2 grid to 0.1 and 1.0.

I then used the test session a second time for the final model. So it was seen twice: once before these
changes and once after. I picked the changes using training data, but it was the first test result that
made me look. The final score may be a bit too high because of that. A new session would give a fairer
number.

### 3.3 Results on the held-out test session (s03, a second person)

| Metric | MLP | Baseline |
|---|---|---|
| Accuracy | **0.841** | 0.735 |
| Macro-F1 | **0.837** | 0.722 |
| LID_OPEN recall | **0.647** | 0.412 |

MLP confusion matrix (rows: true, columns: predicted):

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 34 | 0 | 0 | 0 |
| **LID_OPEN** | 7 | 22 | 0 | 5 |
| **CARRIED** | 3 | 3 | 26 | 2 |
| **KNOCKED** | 0 | 0 | 1 | 29 |

| class | precision | recall | F1 |
|---|---|---|---|
| RESTING | 0.773 | 1.000 | 0.872 |
| LID_OPEN | 0.880 | 0.647 | 0.746 |
| CARRIED | 0.963 | 0.765 | 0.852 |
| KNOCKED | 0.806 | 0.967 | 0.879 |

Baseline confusion matrix:

| true \ predicted | RESTING | LID_OPEN | CARRIED | KNOCKED |
|---|---|---|---|---|
| **RESTING** | 34 | 0 | 0 | 0 |
| **LID_OPEN** | 6 | 14 | 3 | 11 |
| **CARRIED** | 2 | 0 | 26 | 6 |
| **KNOCKED** | 0 | 7 | 0 | 23 |

**Discussion.**

- The MLP beats the baseline by 10.6 points of accuracy and 0.115 macro-F1. The biggest gain is in
  `LID_OPEN` (+0.235 recall). One tilt threshold doesn't seem to be enough there.
- The main MLP error is `LID_OPEN` read as `RESTING` (7 of 34 windows). This is probably because the test
  participant opened the lid less. Their tilt peaked at 41-79 degrees per 10 s block. In most of the s01
  recording it was about 85-100 degrees.
- The next error is `LID_OPEN` read as `KNOCKED` (5 windows). Moving the lid quickly may look like a
  knock, but I haven't checked those windows one by one.
- The classes are almost even (30 test windows for KNOCKED and 34 for the others). So imbalance probably
  isn't the reason for the errors.

---

## 4. STM32Cube and FreeRTOS firmware

### 4.1 Task table

| Task | Prio | Stack (allocated) | Activation | Function | Communication |
|---|---|---|---|---|---|
| sensor | 45 | 2560 B | periodic 20 ms, `vTaskDelayUntil` | IMU + light/proximity acquisition, validation, gyro bias tracking, re-init | ring buffer + mutex; `xTaskNotifyGive` -> infer; capture queue (64) |
| infer | 41 | 3072 B | task notification every 25 samples | features, MLP, baseline, smoothing, dose logic | status mutex; UI queue (12); log queue (16); net queue (8) |
| ui | 33 | 4096 B | periodic 20 ms + UI queue | keys, IR, LCD, LEDs, buzzer, matrix; watchdog | UI queue; IR queue from the EXTI ISR |
| env | 26 | 2560 B | periodic 1 s | AHT10, storage warning, dose reminders, SD check | status mutex; UI/log queues; dose mutex |
| console | 22 | 4096 B | stream buffer from the USART1 RX ISR | commands, benchmark, fault injection | all shared objects |
| logger | 20 | 3072 B | log queue + capture queue | flash event log, capture stream | log mutex; SPI2 bus mutex |
| net | 18 | 6144 B | net queue | optional Wi-Fi/MQTT | drop-oldest queue; never blocks producers |
| wifi_xfer / wifi_handle (RW007) | 40 / 32 | 2048 B each | INT pin / commands | RW007 SPI protocol (Lab 3) | SPI2 bus mutex |
| tcpip (lwIP) | 40 | 2048 B | mailbox | TCP/IP | lwIP mailboxes |
| Tmr Svc / IDLE | 2 / 0 | static | - | - | - |

Measured on the board (`tasks`, 37 s after boot; `docs/evidence/bench_selftest_mem.log`):

| Task | Stack never used (high-water mark) | CPU since boot |
|---|---|---|
| sensor | 1,672 B | 23.2 % |
| infer | 1,584 B | 0.13 % |
| ui | 2,456 B | 4.4 % |
| env | 1,688 B | 0.09 % |
| console | 1,764 B | 0.9 % |
| logger | 2,224 B | 0.13 % |
| net | 5,328 B | 0.08 % |
| wifi_xfer / wifi_handle | 1,796 / 1,836 B | 0.01 / 0.00 % |
| tcpip | 1,860 B | 0.01 % |
| Tmr Svc | 884 B | 0.00 % |
| IDLE | 432 B | 71.0 % |

The sensor task's 23 % is mostly the bit-banged I2C (about 1.5 ms per IMU read every 20 ms). Every
application task kept more than 1.5 KB of unused stack here. After about 15 minutes of running, the
lowest was the env task with 1,488 B (`docs/evidence/tasks-later.log`). The kernel's timer and idle tasks
keep 884 B and 432 B.

### 4.2 Synchronisation and interrupts

| Object | Protects / carries |
|---|---|
| status mutex | `g_status` (copy-in/copy-out only, no I/O while held) |
| window-ring mutex | the 128-sample ring between sensor and infer |
| soft-I2C mutex per bus | I2C2 shared by the IMU, AP3216C and the I2C scan; I2C3 for the AHT10 |
| SPI2 bus mutex | one chip-select window at a time: RW007 vs. W25Q |
| log mutex, dose mutex, stats mutex, UART log mutex | their modules' state; whole log lines |

| IRQ | Priority | Uses FreeRTOS API |
|---|---|---|
| SPI2, EXTI15_10 (RW007 INT) | 5 | yes (FromISR) |
| EXTI9_5 (IR RX), TIM7 (IR TX timing), DMA1 Stream5 (matrix) | 6 | IR RX only (FromISR) |
| USART1 RX | 7 | yes (stream buffer) |
| TIM6 (HAL tick), SysTick/PendSV (kernel) | 15 | - |

`configMAX_SYSCALL_INTERRUPT_PRIORITY` = 5: every ISR that calls the FreeRTOS API is at 5 or lower
urgency. The HAL time base is TIM6, so SysTick belongs to FreeRTOS alone.

### 4.3 Fault handling

| Fault | Detection | Reaction |
|---|---|---|
| IMU read fails | NACK or all-0x00/0xFF data | sample flagged; windows with > 5 % flagged samples rejected ("SENSOR?" + red LED); re-init after 25 failures |
| Light/proximity fails | 10 consecutive failures | MLP inputs unreliable: baseline fallback |
| Missed sampling period | wake-up later than one period | counted; windows spanning a time gap rejected |
| Flash missing or write fails | JEDEC / read-back verify | event log in a RAM ring |
| Task hang | missing heartbeat (sensor, infer, ui) | IWDG (4 s) resets the board; next boot logs "reset cause: watchdog" |
| Stack overflow / assert | FreeRTOS hooks | message on the UART, then the watchdog reset |
| HAL init error / early HardFault | `Error_Handler()`, `HardFault_Handler` | failure stage (and PC) kept in CCM, reset; the next boot prints it |
| HSE does not start | `HAL_RCC_OscConfig` error | PLL from the HSI, same 168 MHz; boot log says so |
| Gyro calibrated while moving | spread of the 50 boot readings | bias set later, in the first still second |
| Network loss | join/MQTT failure | back-off 3-60 s; inference and alerts unaffected |

Tested by fault injection (T6): IMU, light/proximity, flash and task hang. The other reactions are
implemented but were not triggered in a test.

### 4.4 Memory (from `pio run -e rt_spark` and `mem` on the board)

| Region | Used | Size |
|---|---|---|
| Flash | 191,256 B (18.2 %), including the model and 8 self-test windows (25.6 KB) | 1,048,576 B |
| SRAM (.data + .bss) | 82,232 B (62.7 %): lwIP pools, RW007 buffers, LED DMA buffer, statistics rings | 131,072 B |
| CCM | 57,344 B FreeRTOS heap (task stacks, queues) + 16 B boot-failure record | 65,536 B |
| Model | 340 parameters = 1,488 B (weights, biases, standardisation) | |

At run time (`mem`): FreeRTOS heap free 16,816 B; minimum ever free 16,816 B.

---

## 5. System testing and evaluation

| Test | Procedure | Result |
|---|---|---|
| T1 product trials | `tools/trials.py`, 20 per state, live on the board, data never used in training | below (5.1) |
| T2 inference latency | `bench 100` (100 runs on the stored test windows) + live `stats` | features median 443 us / p95 446 us; MLP 52.9 / 55.8 us; **features+MLP median 496 us, p95 499 us**. Live: 503 us median; sample-to-output 17.5 ms |
| T3 footprint | `mem`, `tasks` | 4.4: flash 18.2 %, SRAM 62.7 %, heap minimum 16,816 B; every application task has at least 1,488 B of stack free |
| T4 15-minute soak | `tools/evidence.py soak --minutes 15`, box untouched | **passed**: 0 resets, 0 late periods, 0 sensor read failures, 0 rejected windows; 1,812 windows classified; heap minimum unchanged (16,816 B). No state change or alert. The tool's summary counts 1 alert, but that line was buffered from handling the box before the soak: the board's flash log has no event between 07:40:16 and the end of the soak, which started at 07:41:04. Keys were not tested |
| T5 offline | `tools/evidence.py offline --minutes 5` | inference continued for the full 5 min: 301 logged predictions, all `RESTING` (box untouched), 0 late periods, 0 rejected windows. Reconnection was not tested, because no network was configured |
| T6 controlled failures | `tools/evidence.py fault imu`, `als`, `flash`, `hang` (injected in software, box at rest) | **IMU**: first window rejected 0.4 s after injection, no new predictions for the 21.5 s fault (47 windows rejected), valid windows 2.3 s after clearing. The console kept responding and showed `IMU FAIL`, but also still showed the last state without marking it as old. **Light/proximity**: marked invalid after 1.0 s, source switched to the baseline, readings restored on clearing. **Flash**: logging switched to RAM and back; the record written during the fault (#1994) is missing from the flash log afterwards. **Hang**: the watchdog reset the board; it booted with `reset cause: watchdog (IWDG)`, kept its clock and resumed classifying |
| T7 on-board self-test | `selftest` | 8/8 windows PASS: the C features and MLP match Python |

### 5.1 Product trials

For lid open, carried and knocked, each trial is one action after a beep from the board
(`trials.py --auto`). There are 4 s to go back to rest and then a 5-6 s observation window. The resting
trials are 20 windows of 6 s in a row with nobody touching the box. They are less independent than the
others.

A trial passes if the board reports the expected state. A resting trial passes if it reports nothing
else. Raw results: `docs/evidence/trials/`. Tester P1.

| expected \ reported | RESTING | LID_OPEN | CARRIED | KNOCKED | nothing | correct |
|---|---|---|---|---|---|---|
| **RESTING** | 20 | 0 | 0 | 0 | 0 | **20/20 (100 %)** |
| **LID_OPEN** | 0 | 9 | 3 | 4 | 4 | **9/20 (45 %)** |
| **CARRIED** | 0 | 1 | 10 | 4 | 5 | **10/20 (50 %)** |
| **KNOCKED** | 0 | 1 | 0 | 4 | 15 | **4/20 (20 %)** |

Detection delay from the cue to the reported state (passed trials, n = 23): median 2.6 s, max 5.7 s.

**Failure analysis.** The trials did much worse than the test session (84 %). I think there are three main
reasons:

1. **The trial actions weren't like the training data.** In the knock recordings the box was knocked about
   once a second (48-59 impacts per 70 s). Many training windows had more than one impact. A trial has
   one gentle knock, and 15 of 20 knock trials gave no report. The lid trials were also different: one
   quick open and close instead of 70 s of use.
2. **The knock rule reacts too easily.** The firmware reports `KNOCKED` after one window with
   confidence >= 0.6. The other states need 2 of 3 windows. Lid and carry actions were reported as `KNOCKED` 8 times
   (4 lid trials and 4 carry trials).
3. **The delay and the scoring tool.** A state needs 2 of the last 3 windows (hop 0.5 s, window 2 s). A
   short action may end before that. The tool also only sees a change of state. If the board was still
   showing the right state from the last trial, it would count as "nothing". The CSV files can't show how
   often this happened.

**Limits of the timing.** The board's log also has knocks between the observation windows of the knock run
(`docs/evidence/flash-event-log.log`). So some "nothing" results may just be late actions or late
detections. Three passes also came within 0.6 s of the cue (lid open 0.11 s and 0.43 s, carried 0.54 s).
That is very fast for a 2 s window, so the movement may have started before the beep. I left the scores as
measured. The delays are approximate.

Resting worked well. There were no false alarms in the 20 trials or in the 15-minute soak.

### 5.2 Limitations and improvements

**Not tested:** dose logging, the double-dose warning, reminders, the keys, the IR receiver, the microSD
card and Wi-Fi upload. No dose times were set, so the board logged lid openings only as
`LID_UNSCHEDULED`. The trials show how well it recognises states. They don't show that the full dose
function works.

What I would do next:

1. **Record better training data.** Knocks passed only 4/20 (5.1). I would record single knocks and short
   lid openings from more people and then run the trials again on a new session.
2. **Add a second check for knocks.** There were 8 false `KNOCKED` reports in the lid and carry trials
   (5.1). A knock could also need a peak jerk above the baseline threshold (16 g/s) and a closed lid.
3. **Fix the trial tool.** It should read the current state at each beep, so a state that is already
   showing gets counted (5.1, point 3).
4. **Record more sessions.** Two training sessions aren't really enough to choose a model (fold scores
   0.58-0.73). I also had to use the test session twice (3.2).
5. **Handle faults better.** T6 showed that the old state stays on display while the IMU is faulty. It
   should be marked as old. Records kept in RAM should also be copied to flash later.
6. **Sort out the hardware.** Swap boards or firmware to find the LCD fault (2.5). Add a coin cell so the
   clock keeps time when unplugged (2.2).

---

## 6. References

1. PlatformIO, STM32Cube framework: https://docs.platformio.org/en/stable/frameworks/stm32cube.html
2. PlatformIO, ST STM32 platform and custom boards: https://docs.platformio.org/en/latest/platforms/ststm32.html
3. FreeRTOS kernel documentation: https://www.freertos.org/Documentation/RTOS_book.html
4. STMicroelectronics, STM32CubeF4 and RM0090 STM32F405/407 reference manual: https://www.st.com/en/embedded-software/stm32cubef4.html
5. RT-Thread, RT-Spark BSP: https://github.com/RT-Thread/rt-thread/tree/master/bsp/stm32/stm32f407-rt-spark
6. RT-Thread Studio, RT-Spark SDK examples: https://github.com/RT-Thread-Studio/sdk-bsp-stm32f407-spark
7. TDK InvenSense ICM-20608-G datasheet; Lite-On AP3216C datasheet; ASAIR AHT10/AHT21 datasheets; Winbond W25Q64/W25Q128 datasheets; Sitronix ST7789V datasheet; Worldsemi WS2812B datasheet
8. Pedregosa et al., "Scikit-learn: Machine Learning in Python", JMLR 12, 2011
