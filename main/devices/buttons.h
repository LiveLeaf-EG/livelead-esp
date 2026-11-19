#ifndef LIVELEAF_DEVICES_BUTTONS_H
#define LIVELEAF_DEVICES_BUTTONS_H

#include <stdint.h>

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"

#define BUTTON_PIN GPIO_NUM_17
#define DEBOUNCE_TIME_US 200000 // 200ms

// 1. Declare the event base and event IDs
ESP_EVENT_DECLARE_BASE(BUTTON_EVENTS);
enum {
    BUTTON_EVENT_CLICKED
};

void button_init(void);

#endif // LIVELEAF_DEVICES_BUTTONS_H