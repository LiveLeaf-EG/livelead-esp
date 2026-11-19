#include "main_app.h"
#include <stdint.h>
#include "devices/buzzer.h"
#include "../devices/buttons.h"
#include "../devices/lcd.h"
#include "../devices/led.h"
#include "esp_err.h"
#include "../wifi/ap.h"
#include "../wifi/driver.h"
#include "../sensors/ldr.h"
#include "../sensors/water_level.h"
#include "../sensors/adc.h"
#include "../sensors/soil_sensor.h"
#include "../sensors/dht11.h"
#include "../devices/led.h"
#include "../devices/lcd.h"
#include "../devices/water_pump.h"
#include "../wifi/ntp.h"
#include "../wifi/sta.h"
#include <stdio.h>
#include "esp_log.h"
#include "freertos/task.h"
#include "fs/nvs_driver.h"
#include "nvs.h"
#include <sys/stat.h>

#define ADC_MAX          4095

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


Metrics_t get_metrics(void)
{
    Metrics_t metrics;

    if (dht11_read(&metrics.temp, &metrics.humidity) != ESP_OK) {
        metrics.temp = metrics.humidity = -1;
    }

    if (ldr_read(&metrics.ldr) != ESP_OK) {
        metrics.ldr = -1;
    }

    if (soilsensor_read(&metrics.soil) != ESP_OK) {
        metrics.soil = -1;
        metrics.soil_percent = -1;
    } else {
        metrics.soil_percent = 100 - (((float)metrics.soil / 4095.0f) * 100.0f);
    }

    metrics.tank = waterlevel_read();

    return metrics;
}

void get_current_time(char* buffer)
{
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    strftime(buffer, 32, "%Y-%m-%d %H:%M:%S", &timeinfo);
}

uint8_t alert_action(void)
{
    ESP_LOGI(TAG, "alert_action called from task: %s", pcTaskGetName(NULL));
    ESP_LOGI(TAG, "Checking alerts...");

    uint8_t alert_code = 0; // 0000 0000

    nvs_handle_t handle = open_nvs_handle();

    int32_t temp_h, humi_h, soil_h;
    int32_t temp_l, humi_l, soil_l;

    ESP_LOGI(TAG, "Reading thresholds from NVS...");
    read_nvs_int(handle, &temp_h, "h_temp");
    read_nvs_int(handle, &temp_l, "l_temp");
    read_nvs_int(handle, &humi_h, "h_humi");
    read_nvs_int(handle, &humi_l, "l_humi");
    read_nvs_int(handle, &soil_h, "h_soil");
    read_nvs_int(handle, &soil_l, "l_soil");

    close_nvs(handle);

    Metrics_t metrics = get_metrics();

    if (metrics.temp < temp_l) alert_code |= 0x01; // Bit 0 for low temperature (0000 0001)
    if (metrics.temp > temp_h) alert_code |= 0x02; // Bit 1 for high temperature (0000 0010)
    if (metrics.humidity < humi_l) alert_code |= 0x04; // Bit 2 for low humidity (0000 0100)
    if (metrics.humidity > humi_h) alert_code |= 0x08; // Bit 3 for high humidity (0000 1000)

    if (metrics.soil > soil_l){ // bit 4 for low soil moisture (0001 0000)
      alert_code |= 0x10;
      if (!metrics.tank){ // bit 6 for empty tank (0100 0000)
          alert_code |= 0x40;
          led_yellow_on();
          play_alarm();
      }else{
        led_yellow_off();
        int duration = 5000;
        xTaskCreate( start_watering,
                                "Start Watering",
                                2048,
                                (void *)(int)duration,
                                3,
                                NULL );
      }
    }

    if (metrics.soil < soil_h) alert_code |= 0x20; // bit 5 for high soil moisture (0010 0000)

    return alert_code;
}

void write_metrics_logs(void){
    ESP_LOGI(TAG, "Writing metrics logs...");
    Metrics_t metrics = get_metrics();

    const char *filepath = "/data/log_metrics.csv";

    struct stat st;
    bool needs_header = false;

    // stat() returns -1 if the file doesn't exist
    // st.st_size == 0 means the file exists but has 0 bytes (empty)
    if (stat(filepath, &st) != 0 || st.st_size == 0) {
        needs_header = true;
    }

    // Open file in append mode ("a") to add lines without overwriting
    // Use "w" mode if you want to overwrite/create a fresh file every time
    FILE *file = fopen(filepath, "a");
    if (file == NULL) {
        ESP_LOGE(TAG, "Error opening file");
        return;
    }

    if(needs_header){
        fprintf(file, "time,soil moisture(%%),temperature(C),humidity(%%),lamp(LDR Raw 0-4095),tank(full/empty)\n");
    }
    
    char buf[64]; // for time
    get_current_time(buf);

    // Write formatted line: timestamp, string, integer, float with 2 decimals
    int chars_written = fprintf(file, "%s,%f,%f,%f,%d,%s\n", 
        buf
        , metrics.soil_percent
        , metrics.temp, metrics.humidity
        , metrics.ldr
        , metrics.tank ? "full" : "empty"
    );

    if (chars_written < 0) {
        ESP_LOGE(TAG, "Error writing to file");
        fclose(file);
        return;
    }

    ESP_LOGI(TAG, "Log saved!");

    // Flush and close the file
    fclose(file);

}

void statues_updater(void *pvParameters){
    hd44780_t *lcd = (hd44780_t *)pvParameters;

    lcd_print_log(lcd, "Ready!");
    vTaskDelay(pdMS_TO_TICKS(5000));

    Metrics_t metrics = get_metrics();
    // lcd_print_wifi(lcd);
    lcd_print_value(lcd, "TEMP", metrics.temp, "C", (metrics.temp < 40));
    lcd_print_value(lcd, "HUMI", metrics.humidity, "%%", (metrics.humidity < 50));
    lcd_print_value(lcd, "LAMP", metrics.ldr, "RAW", (metrics.ldr < 2048));
    lcd_print_value(lcd, "SOIL", 100 - (((float)metrics.soil / 4095.0f) * 100.0f), "%%", (metrics.soil < 2048));
    lcd_print_value(lcd, "TANK", metrics.tank, "%%", metrics.tank);

    vTaskDelay(pdMS_TO_TICKS(5000));

    int32_t interval = 1;
    nvs_handle_t handle = open_nvs_handle();
    read_nvs_int(handle, &interval, "interval");
    close_nvs(handle);

    ESP_LOGI(TAG, "Interval read from NVS: %d hours", interval);

    if (interval <= 0) {
        ESP_LOGW(TAG, "Interval is non-positive (%d). Defaulting to 1 hour.", interval);
        interval = 6; // Default to 6 hour if the interval is invalid
    }

    while (1) {
        ESP_LOGI(TAG, "Updating metrics...");
        write_metrics_logs();

        ESP_LOGI(TAG, "Checking alerts...");
        alert_action();

        ESP_LOGI(TAG, "Metrics logged and alerts checked. Next update in %d hours.", interval);
        vTaskDelay(pdMS_TO_TICKS((int)interval * 3600 * 1000)); // (DONE) get interval value from NVS
    }
}

esp_err_t start_app(){
    start_mdns();
    print_time();

    relay_init();
    init_buzzer();
    
    play_startup();

    led_config();
    adc_manager_init();
    button_init();
    waterlevel_init();
    
    hd44780_t *lcd = lcd_drv_init(); // dead code

    xTaskCreate( statues_updater,
        "Sensor Thread Read",
        2048,
        (void *)lcd,
        3,
        NULL );

    return ESP_OK;
}
