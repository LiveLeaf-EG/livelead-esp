#ifndef WIFI_DRIVER_H
#define WIFI_DRIVER_H

#include <esp_wifi.h>
#include <lwip/ip4_addr.h>

#include <esp_check.h>
#include <esp_log.h>

void wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data);
esp_err_t wifi_setup(void);
esp_err_t dhcp_setup(esp_netif_t* network);

#endif