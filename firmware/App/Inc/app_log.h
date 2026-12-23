/* app_log.h - thread-safe logging to USART1 (ST-LINK virtual COM port, 115200 8N1). */
#ifndef APP_LOG_H
#define APP_LOG_H

void app_log_init(void);
/* "[ticks] text\r\n" */
void app_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Writes the bytes unchanged (capture stream lines). */
void app_log_raw(const char *text, int len);
/* For fault handlers: no mutex, no formatting. */
void app_log_panic(const char *text);

#endif
