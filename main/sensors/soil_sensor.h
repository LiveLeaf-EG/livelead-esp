#ifndef SOIL_SENSOR_H
#define SOIL_SENSOR_H

#include "esp_err.h"
#include <stdio.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/i2c_master.h"

esp_err_t soilsensor_init(void);
esp_err_t soilsensor_read(int* target);
void soilsensor_start_thread(void);
void i2c_master_init(i2c_master_bus_handle_t *bus_handle, i2c_master_dev_handle_t *dev_handle);
void chirp_loop(void* pvParameters);

#endif