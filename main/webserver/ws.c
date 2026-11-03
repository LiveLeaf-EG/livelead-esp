#include "ws.h"

#include <stdio.h>
#include <string.h>
#include "app/main_app.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "cJSON.h"
#include "fs/nvs_driver.h"

static const char *TAG = "LIVELEAF_WS";

esp_websocket_client_handle_t ws_client;

// ---------------------------------------------------------
// WebSocket Event Loop
// ---------------------------------------------------------
static void websocket_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data) {
    esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;
    
    switch (event_id) {
        case WEBSOCKET_EVENT_CONNECTED:
            ESP_LOGI(TAG, "WebSocket Connected");
            break;
            
            case WEBSOCKET_EVENT_DATA:
            // Ensure data is text (0x01) or continuation (0x09), skip binary
            if (data->op_code != 0x01 && data->op_code != 0x09) break;
            
            // Safety Check: Ensure there is data
            if (data->data_len == 0 || data->data_ptr == NULL) break;
            
            // 1. Engine.IO Handshake response (Server sends '0' + JSON)
            if (data->data_ptr[0] == '0') {
                ESP_LOGI(TAG, "Engine.IO Handshake received. Sending Socket.IO connect (40)...");
                esp_websocket_client_send_text(ws_client, "40", 2, portMAX_DELAY);
                break;
            }
            
            // 2. Engine.IO Ping request (Server sends '2') -> Client must reply with Pong ('3')
            if (data->data_ptr[0] == '2') {
                ESP_LOGI(TAG, "Engine.IO Ping received. Replying with Pong (3)...");
                esp_websocket_client_send_text(ws_client, "3", 1, portMAX_DELAY);
                break;
            }
            
            // 3. Socket.IO Event received (Server sends '42' + Array)
            if (data->data_len >= 2 && strncmp(data->data_ptr, "42", 2) == 0) {
                
                // Safely copy payload to a null-terminated buffer
                int payload_len = data->data_len - 2;
                if (payload_len <= 0) break;

                // Allocate memory dynamically to handle varying payload sizes safely
                char *json_buf = malloc(payload_len + 1);
                if (json_buf == NULL) {
                    ESP_LOGE(TAG, "Failed to allocate memory for JSON payload");
                    break;
                }

                memcpy(json_buf, data->data_ptr + 2, payload_len);
                json_buf[payload_len] = '\0'; // Null-terminate safely

                ESP_LOGI(TAG, "Received Event: %s", json_buf);

                // Parse with cJSON
                cJSON *root = cJSON_Parse(json_buf);
                if (root != NULL && cJSON_IsArray(root) && cJSON_GetArraySize(root) == 2) {

                    cJSON *event_name = cJSON_GetArrayItem(root, 0);
                    cJSON *event_data_obj = cJSON_GetArrayItem(root, 1);

                    if (cJSON_IsString(event_name) && strcmp(event_name->valuestring, "device_command") == 0) {
                        cJSON *action = cJSON_GetObjectItem(event_data_obj, "action");
                        
                        if (cJSON_IsString(action)) {
                            if (strcmp(action->valuestring, "pump_on") == 0) {
                                ESP_LOGI(TAG, "INTERRUPT: Turning on Water Pump!");
                            // } else if (strcmp(action->valuestring, "pump_off") == 0) {
                                // ESP_LOGI(TAG, "INTERRUPT: Turning off Water Pump!");

                            } else if (strcmp(action->valuestring, "push_sensor_val") == 0){
                                push_sensor_data();
                            } 
                        }
                    }
                    cJSON_Delete(root);
                } else {
                    ESP_LOGW(TAG, "Failed to parse JSON or unexpected format");
                }
                
                free(json_buf); // Free the safely allocated buffer
            }
            break;

        case WEBSOCKET_EVENT_DISCONNECTED:
            ESP_LOGI(TAG, "WebSocket Disconnected");
            break;
    }
}

// ---------------------------------------------------------
// Init & Push Data
// ---------------------------------------------------------
void app_websocket_start(void) {
    nvs_handle_t handle = open_nvs_handle();
    char ws_uri[512];

    int ip_len = read_nvs_str_size(handle, "ip");
    if(ip_len == -1) return;
    int token_len = read_nvs_str_size(handle, "token");
    char ip[ip_len], token[token_len];

    read_nvs_str(handle, ip, "ip", ip_len);
    read_nvs_str(handle, token, "token", token_len);

    snprintf(ws_uri, sizeof(ws_uri), "ws://%s:5000/socket.io/?EIO=4&transport=websocket&token=%s", ip, token);

    esp_websocket_client_config_t websocket_cfg = {
        .uri = ws_uri,
    };

    ws_client = esp_websocket_client_init(&websocket_cfg);
    esp_websocket_register_events(ws_client, WEBSOCKET_EVENT_ANY, websocket_event_handler, (void *)ws_client);
    esp_websocket_client_start(ws_client);
}

// Call this from a FreeRTOS task to periodically send data
void push_sensor_data(void) {
    if (esp_websocket_client_is_connected(ws_client)) {

        char payload[256];

        Metrics_t data = get_metrics();

        cJSON *root = cJSON_CreateObject();
        if (root == NULL) {
            return;
        }

        cJSON_AddNumberToObject(root, "temp",  (double)data.temp);
        cJSON_AddNumberToObject(root, "humi",  (double)data.humidity);
        cJSON_AddNumberToObject(root, "lamp",  (double)data.ldr);
        cJSON_AddNumberToObject(root, "soil",  (double)data.soil);
        cJSON_AddNumberToObject(root, "tank",  (double)data.tank);

        char *json_str = cJSON_PrintUnformatted(root);
        if (json_str == NULL) {
            cJSON_Delete(root);
            return;
        }

        // Use json_str BEFORE freeing it
        snprintf(payload, sizeof(payload), "42[\"sensor_data\", %s]", json_str);
                 
        esp_websocket_client_send_text(ws_client, payload, strlen(payload), portMAX_DELAY);
        ESP_LOGI(TAG, "Pushed telemetry: %s", payload);

        // NOW free the memory
        cJSON_free(json_str);
        cJSON_Delete(root);
    }
}