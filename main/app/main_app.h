#ifndef APP_H
#define APP_H

#include "esp_err.h"
#include "nvs_flash.h"

esp_err_t start_setup_server();
esp_err_t start_app(nvs_handle_t *handle);

#endif