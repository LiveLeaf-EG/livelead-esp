#include "main_app.h"
#include "devices/buzzer.h"
#include "devices/lcd.h"
#include "esp_err.h"
#include "../wifi/ap.h"
#include "../wifi/sta.h"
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
    ESP_ERROR_CHECK(
        // dhcp_set_captiveportal_url()
        webserver_register()
    );
    return ESP_OK;
}

void statues_updater(void *pvParameters){
    hd44780_t *lcd = (hd44780_t *)pvParameters;
    float temperature = 0.0f, humidity = 0.0f;
    int ldr_raw = 0;
    int soil_raw = 0;
    int raw_data = 0;

    vTaskDelay(pdMS_TO_TICKS(2000));

    while (1) {
        // DHT11
        if(dht11_read(&temperature, &humidity) != ESP_OK){
            ESP_LOGE(TAG, "failed to Soil Sensor read data");
        }else{
            ESP_LOGI(TAG, "Temperature: %.1f°C, Humidity: %.1f%%\n", temperature, humidity);
        }

        // LDR
        if(ldr_read(&ldr_raw) != ESP_OK){
            ESP_LOGE(TAG, "failed to read data");
        }else{
            ESP_LOGI(TAG, "LDR Sensor data: %d", ldr_raw);
        }

        // Soil Sensor
        if(soilsensor_read(&soil_raw) != ESP_OK){
            ESP_LOGE(TAG, "failed to Soil Sensor read data");
        }else{
            ESP_LOGI(TAG, "Soil Sensor data: %d", soil_raw);
        }

        // water level
        if(waterlevel_read(&raw_data) != ESP_OK){
            ESP_LOGE(TAG, "failed to read data");
        }else{
            ESP_LOGI(TAG, "Water Level Sensor data: %d", raw_data);
        }

        if (raw_data <= 1500) {
            led_yellow_toggle();
        } else {
            led_yellow_toggle();
        }

        char line1[17];
        char line2[17];
        
        snprintf(line1, 17, "T:%d H:%d S:%.1f", (int) temperature, (int)humidity, (100 - ((float)soil_raw/4096.0f) * 100));
        snprintf(line2, 17, "W:%.1f L:%.1f", ((float)raw_data / 4096) * 100, ((float)ldr_raw / 4096) * 100);

        lcd_clear_screen(lcd);
        lcd_write_str(lcd, line1);
        lcd_set_cursor(lcd, 0, 1);
        lcd_write_str(lcd, line2);

        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

esp_err_t start_app(nvs_handle_t *handle){
    // relay_init();
    // start_watering();

    hd44780_t *lcd = lcd_drv_init();

    init_buzzer();
    play_startup();
    
    if(lcd == NULL){
        ESP_LOGE(TAG, "LCD Welcome failed");
    }

    wifi_sta_connect(handle);
    webserver_register();

    led_config();
    adc_manager_init();

    xTaskCreate( statues_updater,
                 "Soil Sensor Thread Read",
                 4096,
                 (void *)lcd,
                 3,
                 NULL );

    // ldr_start_thread();a
    // waterlevel_start_thread();
    // soilsensor_start_thread();
    // dht11_start_thread();

    return ESP_OK;
}