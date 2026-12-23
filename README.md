# DoseBox: an edge-AI pill-organizer companion (BCA182 Laboratory Activity 4)

DoseBox turns the RT-Thread **RT-Spark** board (STM32F407ZGT6) into a companion that sits on the lid of a
weekly pill organizer. It recognises how the box is being handled, using a small neural network that runs
**on the STM32 itself**. It uses that to log doses, warn about double doses, remind about missed doses and
flag knocks and bad storage conditions. It works fully offline: Wi-Fi only uploads events when it is
available.

```
 Sense (50 Hz)              Process (every 0.5 s)       Infer locally (STM32F407)   Act                          Record / transmit
 ICM20608 accel + gyro  -->  2 s window, 16 features -->  MLP 16->h->4 + rule      -->  LCD, RGB matrix, LEDs,  -->  W25Q flash event log
 AP3216C light + prox        (stats, jerk, DFT bands)     baseline (fallback)          buzzer; keys + IR remote     (RAM fallback); optional
 AHT10 temp/RH (context)                                  + dose logic, RTC schedule                                Wi-Fi/MQTT upload
```

| Handling state | Meaning (label definition) | What the product does |
|---|---|---|
| `RESTING` | box closed, standing still | idle; reminders run on schedule |
| `LID_OPEN` | lid open, hand taking/touching pills | logs the dose if one is due, warns "already taken at HH:MM" if a dose was logged < 4 h ago |
| `CARRIED` | box picked up and carried | shown and logged (context for the caregiver log) |
| `KNOCKED` | bump, tip-over or short drop | alarm "check for spilled pills" until acknowledged |

> **Status:** the model in `firmware/App/Model/model_data.h` (`mlp16-1f2ed746`) is trained on real board
> recordings. Held-out session: accuracy 0.841, macro-F1 0.837. Live trials were weaker (20/9/10/4 of 20
> for resting/lid open/carried/knocked), and the LCD does not work on the test board. Results, untested
> functions and limitations are in [docs/laboratory-report.md](docs/laboratory-report.md).

## Repository layout

```
firmware/                 PlatformIO project (STM32Cube HAL + FreeRTOS 10.3.1)
  platformio.ini          env rt_spark (board) and native (PC tests)
  boards/rt_spark.json    RT-Spark board manifest (8 MHz HSE, LSE, 1 MB flash, 128 KB SRAM + 64 KB CCM)
  scripts/                linker script (with a CCM section for the RTOS heap), FPU flags, native-test PATH
  Core/                   CubeMX-generated start-up code (clock, SPI2, USART1, FreeRTOS port)
  App/Inc, App/Src        drivers, tasks and product logic (see "Firmware" below)
  App/Model               hardware-independent ML core: features.c, classifier.c, model_data.h (generated)
  test/test_model         native test: C features + MLP must match the Python reference
ml/                       features.py (mirror of features.c), dataset.py, train.py, synth.py, results/
tools/                    capture.py (record board data), trials.py (product trials), evidence.py (logs)
data/                     your board recordings + sessions.csv (train/test split by session)
docs/                     laboratory report, data-collection protocol, evidence logs
```

## Build and flash

Requirements: VS Code + PlatformIO (or `pip install platformio`), the on-board ST-LINK (USB), Python 3.10+.

```powershell
cd firmware
pio run -e rt_spark                 # build
pio run -e rt_spark -t upload       # flash through the on-board ST-LINK
pio device monitor -e rt_spark      # console, 115200 8N1 (type: help)
pio test -e native                  # PC test: C feature extraction + MLP vs. the Python reference
```

Optional network upload: copy `firmware/App/Inc/wifi_config.h.example` to `wifi_config.h` and fill it in
(the file is git-ignored). Without it the firmware runs offline, and the RW007 Wi-Fi module is only
started and checked for diagnostics.

## Data, training and deployment

```powershell
pip install -r requirements.txt
# 1. record (board connected, see docs/data-collection.md for the protocol and the session plan)
python tools/capture.py --port COM5 --session s01 --split train --label RESTING --seconds 70
# 2. train + evaluate on held-out sessions + export firmware/App/Model/model_data.h
python ml/train.py
# 3. check the exported model on the PC, then rebuild and flash
cd firmware; pio test -e native; pio run -e rt_spark -t upload
# 4. on the board: selftest, bench 100, stats
```

`ml/train.py` writes `ml/results/results.md` with the confusion matrices, per-class precision/recall,
the baseline comparison and the misclassified windows. It also writes `metrics.json` and
`model.json` (weights + training configuration).

## Firmware

| Task | Prio | Stack | Activation | Job | Communication |
|---|---|---|---|---|---|
| sensor | 45 | 2560 B | every 20 ms (`vTaskDelayUntil`) | IMU 50 Hz, light/proximity 10 Hz, validation | window ring (mutex), task notification to infer every 25 samples, capture queue |
| infer | 41 | 3072 B | notification (every 0.5 s) | features, MLP, baseline, smoothing, dose logic | status mutex, UI queue, log queue, net queue |
| ui | 33 | 4096 B | every 20 ms + UI queue | keys, IR remote, LCD, LEDs, buzzer, RGB matrix, watchdog | UI queue (from all tasks), IR queue (from ISR) |
| env | 26 | 2560 B | every 1 s | AHT10, storage warning, dose reminders, microSD check | status mutex, UI/log queues |
| console | 22 | 4096 B | UART RX stream buffer (from ISR) | command line, benchmark, fault injection | all of the above |
| logger | 20 | 3072 B | log queue / capture queue | event log in W25Q flash (RAM fallback), capture stream | SPI2 bus mutex (shared with RW007) |
| net | 18 | 6144 B | net queue | optional Wi-Fi + MQTT upload, reconnect with back-off | never blocks other tasks (drop-oldest queue) |

The console (`help`) covers `status`, `tasks` (stack high-water marks, CPU %), `mem`, `stats` (live
latency median/p95), `bench 100 csv`, `selftest`, `time`, `dose set 1 08:00`, `log`, `capture on|off`,
`wifi on|off|scan` and `fault imu|als|flash|hang|none` (controlled failure tests).

Hold **LEFT** for the diagnostics mode, which has five pages: sensors, keys and outputs, storage and
clock, IR and Wi-Fi, RTOS and model. **UP** runs the test for the current page. Every fitted module is
reachable there.

## Troubleshooting

| Symptom | Check |
|---|---|
| `ICM20608 not found` / `AP3216C NOT FOUND` | console `i2cscan`: expect 0x10, 0x1E and 0x68 on I2C2 (PF1/PF0) and 0x38 on I2C3 (PE0/PE1) |
| LCD stays black, log says `id 000000` | FSMC wiring/timing; LCD ID should read 0x81B3 (ST7789V3) per the RT-Thread BSP |
| `W25Q flash: NOT FOUND` | SPI2 (PB13/PC2/PC3), CS PB12; the event log then runs from RAM (shown on the LCD) |
| RTC source `LSI` | the 32.768 kHz crystal did not start; the time drifts (LSI is ~ +-10 %) |
| capture shows sequence gaps | close other serial programs; use a data-capable USB cable |
| `pio test -e native` cannot find gcc | the `native` env installs MinGW itself; run it again after the first download |
| upload fails | ST-LINK driver; `pio run -t upload` needs the board's ST-LINK USB port, not a power-only port |

## Licence and attribution

My own code (App/, ml/, tools/, docs/) is MIT licensed (see `LICENSE`). Third-party code keeps its licence:
STM32CubeF4 HAL/CMSIS (BSD-3-Clause, STMicroelectronics), FreeRTOS kernel (MIT), lwIP (BSD), AWS coreMQTT
(MIT), and the RW007 SPI protocol ported from RT-Thread's rw007 package (Apache-2.0). The RT-Spark pin
map, LCD init sequence and LED-matrix timer/DMA choice follow RT-Thread's RT-Spark BSP and SDK
(Apache-2.0), used for hardware facts only. The Wi-Fi/MQTT network layer is reused from my BCA182
Laboratory Activity 3.

The firmware is built on my Lab 3 project:
https://github.com/uninhabitableelbow/bca182-activity-recognition
