/*
 * net.h - OPTIONAL event upload over Wi-Fi (RW007) + MQTT, reusing the Lab 3 network stack.
 * The product decision never depends on it: producers post into a queue without waiting,
 * and the queue drops the oldest message when the network is slow or absent.
 */
#ifndef NET_H
#define NET_H

void net_init_queue(void);                      /* before the scheduler */
void net_publish_state(int cls, float confidence);
void net_publish_text(const char *type, const char *detail);
void net_request_scan(void);                    /* console "wifi scan" */
int net_has_credentials(void);

#endif
