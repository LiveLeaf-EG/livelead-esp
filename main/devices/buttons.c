#include "devices/buttons.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "../fs/nvs_driver.h"
#include "../devices/buzzer.h"

#define BUTTON_GPIO GPIO_NUM_17  // Change to your target GPIO pin

void button_task(void *pvParameters) {
    while (1) {
        // Read button state (0 = pressed, 1 = released)
        int level = gpio_get_level(BUTTON_GPIO);
        if (level == 0) {
            printf("RESET Button is pressed!\n");
            play_reset(); // Play reset sound
            nvs_handle_t nvs_handle = open_nvs_handle();
            store_nvs_int(nvs_handle, "wifi_setup", 0);
            commit_nvs(nvs_handle);
            close_nvs(nvs_handle);
            esp_restart(); // Restart the ESP32 to trigger Wi-Fi setup
        }
        vTaskDelay(pdMS_TO_TICKS(1000)); // Simple debounce/polling delay
    }
}

void button_init(void)
{
    // Configure the GPIO pin
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON_GPIO),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE, // Enable internal pull-up
    };
    gpio_config(&io_conf);

    xTaskCreate(button_task, "button_task", 2048, NULL, 5, NULL);
}
