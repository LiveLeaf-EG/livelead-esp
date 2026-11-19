// Water Level Sensor, Analog Sensor for the water height
// ADC1 GPIO 35 - CH 7
#include "water_level.h"

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

#define BUTTON_GPIO GPIO_NUM_16  // Change to your target GPIO pin

// global
static const char* TAG = "WATER_LEVEL";

esp_err_t waterlevel_init(){
    // Configure the GPIO pin
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON_GPIO),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE, // Enable internal pull-up
    };
    gpio_config(&io_conf);

    return ESP_OK;
}

// true => full, false => empty
bool waterlevel_read(){
    return (bool)!gpio_get_level(BUTTON_GPIO);
}
