/* app_log.c - thread-safe logging to USART1, also used by printf (lwIP assertions).
 * One mutex serialises whole lines, so lines from different tasks never interleave. */
#include "app_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "usart.h"

static SemaphoreHandle_t log_mutex;

void app_log_init(void)
{
  if (log_mutex == NULL)
    log_mutex = xSemaphoreCreateMutex();
}

static void uart_write(const char *text, size_t len)
{
  HAL_UART_Transmit(&huart1, (const uint8_t *)text, (uint16_t)len, 200);
}

static int lock(void)
{
  int locked = log_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
  if (locked)
    xSemaphoreTake(log_mutex, portMAX_DELAY);
  return locked;
}

void app_log_raw(const char *text, int len)
{
  int locked = lock();
  uart_write(text, (size_t)len);
  if (locked)
    xSemaphoreGive(log_mutex);
}

void app_log(const char *fmt, ...)
{
  char line[224];
  int n = snprintf(line, sizeof line, "[%7lu] ", (unsigned long)xTaskGetTickCount());
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
  va_end(ap);
  strcat(line, "\r\n");
  app_log_raw(line, (int)strlen(line));
}

/* newlib's printf ends up here (overrides the weak _write in syscalls.c). */
int _write(int file, char *ptr, int len)
{
  (void)file;
  app_log_raw(ptr, len);
  return len;
}

void app_log_panic(const char *text)
{
  uart_write("\r\n!!! ", 6);
  uart_write(text, strlen(text));
  uart_write("\r\n", 2);
}
