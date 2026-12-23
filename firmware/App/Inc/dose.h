/*
 * dose.h - decision layer: turns handling states into dose events.
 *
 *  - Each dose slot (time of day, stored in the RTC backup registers) has a window
 *    [time - 60 min, time + 120 min]. Opening the lid inside an open window logs the dose.
 *  - Opening the lid again within 4 h of a logged dose -> "already taken" warning (double dose).
 *  - From the dose time until it is logged: reminder (LCD, amber matrix, beeps every 5 min);
 *    UP / IR remote snoozes 10 min. At +120 min without a dose: logged as MISSED.
 *  - KNOCKED -> "check for spilled pills" alert.
 * Without a set clock the schedule is inactive (shown on the LCD); classification keeps running.
 */
#ifndef DOSE_H
#define DOSE_H

#include <stdint.h>

#define DOSE_WINDOW_BEFORE_MIN 60
#define DOSE_WINDOW_AFTER_MIN  120
#define DOUBLE_DOSE_GUARD_MIN  240
#define REMINDER_REPEAT_MIN    5
#define SNOOZE_MIN             10

void dose_init(void);
void dose_on_state_change(int old_cls, int new_cls, float confidence);   /* infer task */
void dose_tick(void);                                                     /* env task, 1 Hz */
void dose_acknowledge(void);                                              /* ui task (UP / IR) */
void dose_manual_taken(void);                                             /* ui task (RIGHT long) */

int dose_reminding(void);   /* 1 while a reminder is active */
void dose_line_next(char *buf, int size);   /* e.g. "Next dose 20:00" */
void dose_line_last(char *buf, int size);   /* e.g. "Taken 08:03" */
void dose_print_schedule(void);             /* console */

#endif
