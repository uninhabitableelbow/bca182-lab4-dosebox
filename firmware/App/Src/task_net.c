/*
 * task_net.c - optional Wi-Fi + MQTT event upload (lowest application priority).
 * Wi-Fi join and MQTT connect can take seconds; they only ever block this task.
 * Reconnects with a back-off of 3 s doubling to 60 s. Console "wifi off" simulates network loss.
 */
#include <stdio.h>
#include <string.h>

#include "Driver_WiFi.h"
#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "eventlog.h"
#include "mqtt_link.h"
#include "net.h"
#include "queue.h"
#include "rtc_clock.h"
#include "rw007.h"
#include "task.h"
#include "wifi_netif.h"

#if __has_include("wifi_config.h")
#include "wifi_config.h"
#define HAVE_CREDENTIALS 1
#else
#define HAVE_CREDENTIALS 0
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#define MQTT_BROKER_IP "0.0.0.0"
#define MQTT_BROKER_PORT 1883
#define DEVICE_NAME "dosebox"
#endif

#define TOPIC "bca182/dosebox/" DEVICE_NAME "/event"

extern ARM_DRIVER_WIFI Driver_WiFi0;

typedef struct {
  char json[176];
} net_msg_t;

static QueueHandle_t net_q;
static volatile int scan_requested;

int net_has_credentials(void) { return HAVE_CREDENTIALS; }
void net_request_scan(void) { scan_requested = 1; }

void net_init_queue(void) { net_q = xQueueCreate(8, sizeof(net_msg_t)); }

static void enqueue(const net_msg_t *m)
{
  if (xQueueSend(net_q, m, 0) != pdTRUE) {   /* full: keep the newest */
    net_msg_t old;
    xQueueReceive(net_q, &old, 0);
    xQueueSend(net_q, m, 0);
    app_lock();
    g_status.net_dropped++;
    app_unlock();
  }
}

void net_publish_state(int cls, float confidence)
{
  if (!HAVE_CREDENTIALS)
    return;
  net_msg_t m;
  snprintf(m.json, sizeof m.json, "{\"device\":\"%s\",\"t\":%lu,\"type\":\"state\",\"state\":\"%s\",\"p\":%.2f}",
           DEVICE_NAME, (unsigned long)rtc_clock_unix(), CLASS_NAMES[cls], (double)confidence);
  enqueue(&m);
}

void net_publish_text(const char *type, const char *detail)
{
  if (!HAVE_CREDENTIALS)
    return;
  net_msg_t m;
  snprintf(m.json, sizeof m.json, "{\"device\":\"%s\",\"t\":%lu,\"type\":\"%s\",\"detail\":\"%s\"}", DEVICE_NAME,
           (unsigned long)rtc_clock_unix(), type, detail);
  enqueue(&m);
}

static void set_state(net_state_t s)
{
  app_lock();
  g_status.net = s;
  app_unlock();
}

static int wanted(void)
{
  app_lock();
  int w = g_status.wifi_wanted;
  app_unlock();
  return w;
}

static void wait_backoff(uint32_t ms)
{
  for (uint32_t t = 0; t < ms; t += 250) {
    if (scan_requested)
      return;
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

void task_net(void *arg)
{
  (void)arg;
  set_state(NET_STARTING);
  int32_t r = Driver_WiFi0.Initialize(NULL);
  if (r == ARM_DRIVER_OK)
    r = Driver_WiFi0.PowerControl(ARM_POWER_FULL);
  if (r != ARM_DRIVER_OK) {
    app_log("Wi-Fi module (RW007, SPI2) did not start (%ld): network features off", (long)r);
    eventlog_post(EVT_NET, 0xFF, 0, 1);
    set_state(NET_FAILED);
    for (;;)
      vTaskDelay(portMAX_DELAY);
  }
  char module[40];
  if (Driver_WiFi0.GetModuleInfo(module, sizeof module) == ARM_DRIVER_OK)
    app_log("Wi-Fi module: %s", module);

  ARM_WIFI_CONFIG_t cfg = {0};
  cfg.ssid = WIFI_SSID;
  cfg.pass = WIFI_PASSWORD;
  cfg.security = ARM_WIFI_SECURITY_WPA2;
  cfg.wps_method = ARM_WIFI_WPS_METHOD_NONE;

  if (!HAVE_CREDENTIALS)
    app_log("no App/Inc/wifi_config.h: running offline (Wi-Fi checked in diagnostics only)");
  set_state(HAVE_CREDENTIALS ? NET_JOINING : NET_DISABLED);

  uint32_t backoff = 3000;
  for (;;) {
    if (scan_requested) {
      scan_requested = 0;
      wifi_netif_scan_and_log();
    }
    if (!HAVE_CREDENTIALS) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    if (!wanted()) {
      if (Driver_WiFi0.IsConnected()) {
        mqtt_link_close();
        Driver_WiFi0.Deactivate(0);
        app_log("Wi-Fi switched off by the user (offline test)");
        eventlog_post(EVT_NET, 0xFF, 0, 2);
      }
      set_state(NET_OFF_BY_USER);
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }

    if (!Driver_WiFi0.IsConnected()) {
      set_state(NET_JOINING);
      app_log("Wi-Fi: joining \"%s\"...", WIFI_SSID);
      if (Driver_WiFi0.Activate(0, &cfg) != ARM_DRIVER_OK) {
        app_log("Wi-Fi: join failed, retry in %lu s (inference continues offline)", (unsigned long)(backoff / 1000));
        set_state(NET_FAILED);
        wait_backoff(backoff);
        backoff = backoff < 60000 ? backoff * 2 : 60000;
        continue;
      }
      uint32_t ip, mask, gw, dns;
      wifi_netif_get_addr(&ip, &mask, &gw, &dns);
      app_lock();
      g_status.net_ip = ip;
      g_status.net_rssi = (int16_t)rw007_get_rssi();
      app_unlock();
      set_state(NET_CONNECTED);
    }
    if (mqtt_link_connect(MQTT_BROKER_IP, MQTT_BROKER_PORT, DEVICE_NAME) != 0) {
      app_log("MQTT: broker %s unreachable, retry in %lu s", MQTT_BROKER_IP, (unsigned long)(backoff / 1000));
      wait_backoff(backoff);
      backoff = backoff < 60000 ? backoff * 2 : 60000;
      continue;
    }
    backoff = 3000;
    set_state(NET_MQTT_UP);
    app_lock();
    g_status.net_reconnects++;
    app_unlock();
    eventlog_post(EVT_NET, 0xFF, 0, 0);
    net_publish_text("online", DEVICE_FW_VERSION);

    TickType_t last_beat = xTaskGetTickCount();
    while (Driver_WiFi0.IsConnected() && wanted()) {
      net_msg_t m;
      if (xQueueReceive(net_q, &m, pdMS_TO_TICKS(500)) == pdTRUE) {
        if (mqtt_link_publish(TOPIC, m.json, strlen(m.json)) != 0)
          break;
        app_lock();
        g_status.net_published++;
        app_unlock();
      }
      if (xTaskGetTickCount() - last_beat > pdMS_TO_TICKS(30000)) {
        last_beat = xTaskGetTickCount();
        app_lock();
        g_status.net_rssi = (int16_t)rw007_get_rssi();
        app_unlock();
      }
      if (mqtt_link_poll() != 0)
        break;
      if (scan_requested)
        break;
    }
    mqtt_link_close();
    app_log("network: connection lost or stopped - local operation continues");
    set_state(NET_FAILED);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
