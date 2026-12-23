/*
 * app.c - DoseBox: creates the shared objects and tasks, shared status, watchdog, RTOS hooks.
 * See app.h for the task table.
 */
#include "app.h"

#include <string.h>

#include "FreeRTOS.h"
#include "stm32f4xx_hal.h"
#include "app_log.h"
#include "dose.h"
#include "eventlog.h"
#include "ir_nec.h"
#include "net.h"
#include "queue.h"
#include "semphr.h"
#include "soft_i2c.h"
#include "spi_bus.h"
#include "stats.h"
#include "task.h"

app_status_t g_status;
static SemaphoreHandle_t status_mutex;
QueueHandle_t g_ui_queue;
TaskHandle_t g_infer_task, g_ui_task, g_sensor_task;

/* FreeRTOS heap in the 64 KB CCM RAM (configAPPLICATION_ALLOCATED_HEAP = 1). The heap holds
 * the task stacks and kernel objects only: no DMA buffer is ever allocated from it. */
uint8_t ucHeap[configTOTAL_HEAP_SIZE] __attribute__((section(".ccmbss"), aligned(8)));

/* ------------------------------------------------------------------- task table ---- */
typedef struct {
  TaskFunction_t fn;
  const char *name;
  uint16_t stack_words;
  UBaseType_t prio;
  TaskHandle_t *handle;
} task_def_t;

static const task_def_t tasks[] = {
  {task_sensor,  "sensor",  640,  45, &g_sensor_task},
  {task_infer,   "infer",   768,  41, &g_infer_task},
  {task_ui,      "ui",      1024, 33, &g_ui_task},
  {task_env,     "env",     640,  26, NULL},
  {task_console, "console", 1024, 22, NULL},
  {task_logger,  "logger",  768,  20, NULL},
  {task_net,     "net",     1536, 18, NULL},
};

/* ------------------------------------------------------------------- reset cause ---- */
static const char *reset_cause = "unknown";
const char *app_reset_cause(void) { return reset_cause; }

static void read_reset_cause(void)
{
  uint32_t csr = RCC->CSR;
  if (csr & RCC_CSR_IWDGRSTF)      reset_cause = "watchdog (IWDG)";
  else if (csr & RCC_CSR_WWDGRSTF) reset_cause = "window watchdog";
  else if (csr & RCC_CSR_SFTRSTF)  reset_cause = "software reset";
  else if (csr & RCC_CSR_BORRSTF)  reset_cause = "brown-out";
  else if (csr & RCC_CSR_PORRSTF)  reset_cause = "power-on";
  else if (csr & RCC_CSR_PINRSTF)  reset_cause = "reset button / ST-LINK";
  RCC->CSR |= RCC_CSR_RMVF;
}

/* --------------------------------------------------------------------- watchdog ---- */
static volatile uint32_t heartbeats;

void app_heartbeat(uint32_t bit)
{
  taskENTER_CRITICAL();
  heartbeats |= bit;
  taskEXIT_CRITICAL();
}

/* Called by the ui task once per second: feeds the IWDG only if every critical task checked in. */
void app_watchdog_service(void)
{
  taskENTER_CRITICAL();
  uint32_t hb = heartbeats;
  heartbeats = 0;
  taskEXIT_CRITICAL();
  if ((hb & (HB_SENSOR | HB_INFER | HB_UI)) == (HB_SENSOR | HB_INFER | HB_UI))
    IWDG->KR = 0xAAAA;
}

static void watchdog_start(void)
{
  DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;   /* do not reset while halted in the debugger */
  IWDG->KR = 0x5555;
  IWDG->PR = 4;        /* LSI 32 kHz / 64 = 500 Hz */
  IWDG->RLR = 2000;    /* 4 s */
  IWDG->KR = 0xAAAA;
  IWDG->KR = 0xCCCC;
}

/* ------------------------------------------------------------------- shared state ---- */
void app_lock(void)
{
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreTake(status_mutex, portMAX_DELAY);
}
void app_unlock(void)
{
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    xSemaphoreGive(status_mutex);
}
void app_status_snapshot(app_status_t *out)
{
  app_lock();
  *out = g_status;
  app_unlock();
}

void ui_post(const ui_event_t *ev)
{
  if (g_ui_queue)
    xQueueSend(g_ui_queue, ev, 0);
}

static void post_text(ui_ev_type_t type, ui_level_t level, const char *text)
{
  ui_event_t ev = {0};
  ev.type = type;
  ev.level = level;
  strncpy(ev.text, text, sizeof ev.text - 1);
  ui_post(&ev);
}
void ui_alert(ui_level_t level, const char *text) { post_text(UI_EV_ALERT, level, text); }
void ui_info(ui_level_t level, const char *text) { post_text(UI_EV_INFO, level, text); }

/* ------------------------------------------------------------- boot trace ---- */
extern UART_HandleTypeDef huart1;

void app_boot_mark(const char *text)
{
  HAL_UART_Transmit(&huart1, (const uint8_t *)text, (uint16_t)strlen(text), 100);
  HAL_UART_Transmit(&huart1, (const uint8_t *)"\r\n", 2, 100);
}

static void put_hex(const char *name, uint32_t v)
{
  char b[24];
  static const char hx[] = "0123456789ABCDEF";
  size_t n = strlen(name);
  memcpy(b, name, n);
  b[n++] = '=';
  for (int i = 7; i >= 0; i--)
    b[n++] = hx[(v >> (i * 4)) & 0xFu];
  b[n++] = ' ';
  HAL_UART_Transmit(&huart1, (const uint8_t *)b, (uint16_t)n, 100);
}

extern volatile uint32_t g_boot_fail[3];
extern volatile uint32_t g_boot_stage;

void app_boot_report_previous(void)
{
  if (g_boot_fail[0] == 0xB007FA11u) {
    static const char *const stage[] = {"?", "HAL_Init", "clock setup", "peripheral init", "bsp/rtc/RTOS init", "running"};
    uint32_t s = g_boot_fail[1] < 6 ? g_boot_fail[1] : 0;
    app_boot_mark(g_boot_fail[2] ? "!!! previous boot: HARDFAULT during" : "!!! previous boot: Error_Handler during");
    app_boot_mark(stage[s]);
    if (g_boot_fail[2])
      put_hex("PC", g_boot_fail[2]);
    app_boot_mark("");
  }
  g_boot_fail[0] = 0;
}

/* Called from HardFault_Handler with the stacked exception frame (r0 r1 r2 r3 r12 lr pc xpsr). */
void app_fault_dump(const uint32_t *frame)
{
  app_boot_mark("\r\n!!! HARDFAULT");
  put_hex("PC", frame[6]);
  put_hex("LR", frame[5]);
  put_hex("CFSR", SCB->CFSR);
  put_hex("HFSR", SCB->HFSR);
  put_hex("BFAR", SCB->BFAR);
  put_hex("MMFAR", SCB->MMFAR);
  app_boot_mark("");
  g_boot_fail[0] = 0xB007FA11u;   /* reported by the next boot */
  g_boot_fail[1] = g_boot_stage;
  g_boot_fail[2] = frame[6] ? frame[6] : 1u;
  for (int k = 0; k < 12; k++) {    /* red LED blinks ~3 s, then reset (the IWDG may not be running yet) */
    HAL_GPIO_TogglePin(GPIOF, GPIO_PIN_12);
    for (volatile uint32_t i = 0; i < 2000000u; i++) {
    }
  }
  NVIC_SystemReset();
}

/* ------------------------------------------------------------------------ init ---- */
void app_init(void)
{
  app_boot_mark("boot: app_init");
  read_reset_cause();
  app_log_init();
  status_mutex = xSemaphoreCreateMutex();
  g_ui_queue = xQueueCreate(12, sizeof(ui_event_t));
  spi_bus_init();
  soft_i2c_init();
  stats_init();
  eventlog_init_queue();
  dose_init();
  ir_init();
  net_init_queue();
  app_boot_mark("boot: queues ok");

  memset(&g_status, 0, sizeof g_status);
  g_status.cls = g_status.stable_cls = g_status.baseline_cls = -1;
  g_status.wifi_wanted = 1;
  g_status.temp_c = 0.0f;

  for (unsigned i = 0; i < sizeof tasks / sizeof tasks[0]; i++) {
    const task_def_t *t = &tasks[i];
    if (xTaskCreate(t->fn, t->name, t->stack_words, NULL, t->prio, t->handle) != pdPASS)
      app_log("FATAL: could not create task %s (heap free %u)", t->name, (unsigned)xPortGetFreeHeapSize());
  }
  app_boot_mark("boot: tasks created");
  g_boot_stage = 5;
  watchdog_start();
}

/* ------------------------------------------------------------------- RTOS hooks ---- */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  (void)xTask;
  taskDISABLE_INTERRUPTS();
  app_log_panic("STACK OVERFLOW - waiting for the watchdog reset. Task:");
  app_log_panic(pcTaskName);
  for (;;) {
  }
}

void vApplicationMallocFailedHook(void)
{
  app_log("FreeRTOS heap exhausted (free %u bytes)", (unsigned)xPortGetFreeHeapSize());
}

void app_assert_failed(const char *file, int line)
{
  (void)line;
  taskDISABLE_INTERRUPTS();
  app_log_panic("configASSERT failed - waiting for the watchdog reset. File:");
  app_log_panic(file);
  for (;;) {
  }
}
