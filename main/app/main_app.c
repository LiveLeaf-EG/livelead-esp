#include "main_app.h"
#include "devices/buzzer.h"
#include "devices/lcd.h"
#include "esp_err.h"
#include "../wifi/ap.h"
#include "../wifi/driver.h"
#include "../webserver/app.h"
#include "../sensors/ldr.h"
#include "../sensors/water_level.h"
#include "../sensors/adc.h"
#include "../sensors/soil_sensor.h"
#include "../sensors/dht11.h"
#include "../devices/led.h"
#include "../devices/lcd.h"
#include <stdio.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "../devices/water_pump.h"

static const char* TAG = "MAIN APP";

esp_err_t start_setup_server(){    
    ESP_ERROR_CHECK(
        wifi_setup()
    );

    ESP_ERROR_CHECK(
        wifi_ap_setup()
    );
    return ESP_OK;
}

Metrics_t get_formatted_metrics(){
    Metrics_t metrics;

    if(dht11_read(&metrics.temp, &metrics.humidity) != ESP_OK) {
        metrics.temp = metrics.humidity = -1;
    }

    if(ldr_read(&metrics.ldr) != ESP_OK){
        metrics.ldr = -1;
    }

    if(soilsensor_read(&metrics.soil) != ESP_OK){
        metrics.soil = -1;
    }

    if(waterlevel_read(&metrics.tank) != ESP_OK){
        metrics.tank = -1;
    }

    return metrics;
}

void statues_updater(void *pvParameters){
    hd44780_t *lcd = (hd44780_t *)pvParameters;

    lcd_print_log(lcd, "Ready!");
    vTaskDelay(pdMS_TO_TICKS(5000));

    while (1) {
        lcd_print_wifi(lcd);
        
        Metrics_t metrics = get_formatted_metrics();

        lcd_print_value(lcd, "TEMP", metrics.temp, "C", (metrics.temp < 40));
        vTaskDelay(pdMS_TO_TICKS(3000));

        lcd_print_value(lcd, "HUMI", metrics.humidity, "%%", (metrics.humidity < 50));
        vTaskDelay(pdMS_TO_TICKS(3000));

        lcd_print_value(lcd, "LAMP", ((float)metrics.ldr / 4095.0f) * 100.0f, "%%", (metrics.ldr < 2048));
        vTaskDelay(pdMS_TO_TICKS(3000));

        lcd_print_value(lcd, "SOIL", 100 - (((float)metrics.soil / 4095.0f) * 100.0f), "%%", (metrics.soil < 2048));
        vTaskDelay(pdMS_TO_TICKS(3000));

        lcd_print_value(lcd, "TANK", ((float)metrics.tank / 4095.0f) * 100.0f, "%%", (metrics.tank < 2048));
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

esp_err_t start_app(){
    // relay_init();
    // start_watering();

    hd44780_t *lcd = lcd_drv_init();
    init_buzzer();
    play_startup();
    
    lcd_print_log(lcd, "Starting");

    if(lcd == NULL){
        ESP_LOGE(TAG, "LCD Welcome failed");
    }

    lcd_print_log(lcd, "webserver start");

    led_config();
    lcd_print_log(lcd, "LED Config");

    adc_manager_init();
    lcd_print_log(lcd, "sensors init");

    
    xTaskCreate( statues_updater,
        "Sensor Thread Read",
        2048,
        (void *)lcd,
        3,
        NULL );

    return ESP_OK;
}