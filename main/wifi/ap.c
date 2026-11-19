#include "ap.h"
#include <string.h>
#include "esp_log.h"
#include "esp_check.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi/sta.h"

#define ESP_WIFI_SSID     "LiveLeaf Setup"
#define ESP_WIFI_PASS     "liveleaf"
#define ESP_WIFI_CHANNEL  1
#define MAX_STA_CONN      2

#define AP_IP_STR         "192.168.1.1"
#define CAPTIVE_PORTAL_URL "http://" AP_IP_STR "/"

static const char *TAG = "wifi_ap";

/* ---------------- DHCP ---------------- */

static esp_err_t dhcp_setup_captive(esp_netif_t *ap)
{
    esp_netif_ip_info_t ip = {0};
    ip.ip.addr      = esp_ip4addr_aton(AP_IP_STR);
    ip.gw.addr      = ip.ip.addr;
    ip.netmask.addr = esp_ip4addr_aton("255.255.255.0");

    // DHCP server must be stopped while changing its config
    esp_netif_dhcps_stop(ap);

    ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(ap, &ip), TAG, "set ip info");

    // Tell clients to use the ESP as their DNS server
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ip.ip.addr;
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns), TAG, "set dns");

    uint8_t offer_dns = 0x02; // OFFER_DNS
    ESP_RETURN_ON_ERROR(
        esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                               &offer_dns, sizeof(offer_dns)),
        TAG, "offer dns");

    // DHCP option 114 (RFC 8910 captive portal URI)
    ESP_RETURN_ON_ERROR(
        esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                               CAPTIVE_PORTAL_URL, strlen(CAPTIVE_PORTAL_URL)),
        TAG, "captive uri");

    return esp_netif_dhcps_start(ap);
}

/* ---------------- Wildcard DNS ---------------- */

static void dns_server_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "DNS socket/bind failed");
        if (sock >= 0) close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint32_t ap_ip = esp_ip4addr_aton(AP_IP_STR);
    uint8_t buf[512];

    while (1) {
        struct sockaddr_in client;
        socklen_t clen = sizeof(client);
        int len = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&client, &clen);
        if (len < 12) continue;

        // Skip the question name
        int i = 12;
        while (i < len && buf[i] != 0) i += buf[i] + 1;
        i += 1;                       // null terminator
        if (i + 4 > len) continue;
        uint16_t qtype = (buf[i] << 8) | buf[i + 1];
        int q_end = i + 4;            // end of question section

        // Build response in place
        buf[2] = 0x81; buf[3] = 0x80; // response, recursion available
        buf[6] = 0; buf[7] = 0;       // ANCOUNT = 0 by default
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        int out = q_end;

        if (qtype == 1) {             // A record -> answer with AP IP
            buf[7] = 1;
            buf[out++] = 0xC0; buf[out++] = 0x0C; // name pointer
            buf[out++] = 0x00; buf[out++] = 0x01; // type A
            buf[out++] = 0x00; buf[out++] = 0x01; // class IN
            buf[out++] = 0; buf[out++] = 0; buf[out++] = 0; buf[out++] = 60; // TTL
            buf[out++] = 0x00; buf[out++] = 0x04; // rdlength
            memcpy(&buf[out], &ap_ip, 4);
            out += 4;
        }
        sendto(sock, buf, out, 0, (struct sockaddr *)&client, clen);
    }
}

/* ---------------- Captive redirect (registered by your HTTP server) ---------------- */

// Any unknown URL (OS connectivity probes, random sites) -> redirect to the portal page
esp_err_t captive_redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    // Drain any request body so it isn't parsed as the next request
    char tmp[128];
    int remaining = req->content_len;
    while (remaining > 0) {
        int r = httpd_req_recv(req, tmp, remaining < (int)sizeof(tmp) ? remaining : (int)sizeof(tmp));
        if (r <= 0) break;
        remaining -= r;
    }

    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", CAPTIVE_PORTAL_URL);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "Connection", "close");

    char host[64] = {0};
    httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
    ESP_LOGI("captive", "redirect: %s Host=%s", req->uri, host);

    return httpd_resp_send(req, "Redirecting", HTTPD_RESP_USE_STRLEN);
}
/* ---------------- Main setup ---------------- */

esp_err_t wifi_ap_setup(void)
{
    // Assumes nvs_flash_init(), esp_netif_init() and esp_event_loop_create_default()
    // were already called (in wifi_setup() / app_main)
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    ESP_RETURN_ON_FALSE(ap, ESP_FAIL, TAG, "create ap netif");

    ESP_RETURN_ON_ERROR(dhcp_setup_captive(ap), TAG, "Setup DHCP failed");

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init failed");

    wifi_config_t wifi_config = {
        .ap = {
            .ssid = ESP_WIFI_SSID,
            .ssid_len = strlen(ESP_WIFI_SSID),
            .channel = ESP_WIFI_CHANNEL,
            .password = ESP_WIFI_PASS,
            .max_connection = MAX_STA_CONN,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = { .capable = true, .required = false },
        },
    };

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "set mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wifi_config), TAG, "set config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start wifi");

    xTaskCreate(dns_server_task, "dns_server", 3072, NULL, 5, NULL);

    ESP_LOGI(TAG, "AP up. SSID:%s channel:%d portal:%s",
             ESP_WIFI_SSID, ESP_WIFI_CHANNEL, CAPTIVE_PORTAL_URL);

    start_mdns();
    return ESP_OK;
}