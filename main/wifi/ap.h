#ifndef WIFI_AP_H
#define WIFI_AP_H

#include "esp_err.h"
#include "esp_http_server.h"

esp_err_t wifi_ap_setup(void);
esp_err_t captive_redirect_handler(httpd_req_t *req, httpd_err_code_t err);

#endif