#include "controler.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "app.h"
#include "cJSON.h"
#include "esp_log.h"
#include "fs/nvs_driver.h"
#include "nvs.h"
#include "../sensors/dht11.h"
#include "../sensors/ldr.h"
#include "../sensors/soil_sensor.h"
#include "../sensors/water_level.h"
#include "esp_wifi.h"

static const char* TAG = "Web_Controller";

esp_err_t starting_page_handle(httpd_req_t *req)
{
    FILE *file = NULL;

    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) == ESP_OK) {
        switch (mode) {
            case WIFI_MODE_STA:
                file = fopen("/static/dashboard.html", "r");
                break;
            default:
                file = fopen("/static/setup.html", "r");
                break;
        }
    }

    if (file == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to open HTML file");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "text/html");

    send_req_data(file, req);

    httpd_resp_send_chunk(req, NULL, 0);

    return ESP_OK;
}


esp_err_t setup_wifi_handle(httpd_req_t *req){
    char* buf =  malloc(req->content_len + 1); // + 1 for null terminator
    if(!buf){
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to allocate memory to receive the request");
        return ESP_FAIL;
    }
    
    if(recv_req_data(req, buf) != ESP_OK){
        free(buf);
        buf = NULL;
        ESP_LOGE(TAG, "Recieving request failed!");
        return ESP_FAIL;
    }

    // Parse JSON
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_500(req);
        free(buf);
        buf = NULL;
        return ESP_FAIL;
    }

    cJSON *ssid_input = cJSON_GetObjectItem(root, "ssid");
    cJSON *pwd_input = cJSON_GetObjectItem(root, "pwd");
    
    nvs_handle_t nvs_handle = open_nvs_handle();
    if(nvs_handle == 0){
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to open nvs");
        goto cleanup;
        return ESP_FAIL;
    }

    if (cJSON_IsString(ssid_input) && cJSON_IsString(pwd_input)) {
        store_nvs_str(nvs_handle, "ssid", ssid_input->valuestring);
        store_nvs_str(nvs_handle,  "pwd", pwd_input->valuestring);
        store_nvs_int(nvs_handle, "wifi_setup", 1);
        commit_nvs(nvs_handle);
    }else{
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing SSID or password");
        goto cleanup;
        return ESP_FAIL;
    }

    goto cleanup;

    cleanup:
        // free allocated memory
        if(nvs_handle) close_nvs(nvs_handle);
        nvs_handle = 0;
        if(root) cJSON_Delete(root);
        root = NULL;
        if(buf) free(buf);
        buf = NULL;

    // Send response
    const char *resp = "OK";
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t setup_cloud_credentials(httpd_req_t *req){
    char* buf =  malloc(req->content_len + 1); // + 1 for null terminator
    if(!buf){
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to allocate memory to receive the request");
        return ESP_FAIL;
    }
    
    if(recv_req_data(req, buf) != ESP_OK){
        free(buf);
        buf = NULL;
        ESP_LOGE(TAG, "Recieving request failed!");
        return ESP_FAIL;
    }

    // Parse JSON
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_500(req);
        free(buf);
        buf = NULL;
        return ESP_FAIL;
    }

    cJSON *ssid_input = cJSON_GetObjectItem(root, "token");
    cJSON *pwd_input = cJSON_GetObjectItem(root, "url");
    
    nvs_handle_t nvs_handle = open_nvs_handle();
    if(nvs_handle == 0){
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to open nvs");
        goto cleanup;
        return ESP_FAIL;
    }

    if (cJSON_IsString(ssid_input) && cJSON_IsString(pwd_input)) {
        store_nvs_str(nvs_handle, "token", ssid_input->valuestring);
        store_nvs_str(nvs_handle,  "ip", pwd_input->valuestring);
        commit_nvs(nvs_handle);
    }else{
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing SSID or password");
        goto cleanup;
        return ESP_FAIL;
    }

    goto cleanup;

    cleanup:
        // free allocated memory
        if(nvs_handle) close_nvs(nvs_handle);
        nvs_handle = 0;
        if(root) cJSON_Delete(root);
        root = NULL;
        if(buf) free(buf);
        buf = NULL;

    // Send response
    const char *resp = "OK";
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t read_endpoint_handle(httpd_req_t *req)
{
    float temperature = 0.0f, humidity = 0.0f;
    int ldr_raw = 0, soil_raw = 0, water_raw = 0;

    if (dht11_read(&temperature, &humidity) != ESP_OK) { temperature = -1; humidity = -1; }
    if (ldr_read(&ldr_raw) != ESP_OK)                  { ldr_raw = -1; }
    if (soilsensor_read(&soil_raw) != ESP_OK)          { soil_raw = -1; }
    if (waterlevel_read(&water_raw) != ESP_OK)         { water_raw = -1; }

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return httpd_resp_send_500(req);
    }

    cJSON_AddNumberToObject(root, "temp",  (double)temperature);
    cJSON_AddNumberToObject(root, "humi",  (double)humidity);
    cJSON_AddNumberToObject(root, "lamp",   (double)ldr_raw);
    cJSON_AddNumberToObject(root, "soil",  (double)soil_raw);
    cJSON_AddNumberToObject(root, "tank", (double)water_raw);

    char *json_str = cJSON_PrintUnformatted(root);
    if (json_str == NULL) {
        cJSON_Delete(root);
        return httpd_resp_send_500(req);
    }

    // all headers must be set BEFORE httpd_resp_send()
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t err = httpd_resp_send(req, json_str, HTTPD_RESP_USE_STRLEN);

    cJSON_free(json_str);
    cJSON_Delete(root);
    return err;
}