#include "controler.h"
#include "esp_http_server.h"

static const httpd_uri_t starting_page_uri= {
    .uri       = "/",               // the address at which the resource can be found
    .method    = HTTP_GET,          // The HTTP method (HTTP_GET, HTTP_POST, ...)
    .handler   = starting_page_handle, // The function which process the request
    .user_ctx  = NULL               // Additional user data for context
};

static const httpd_uri_t setup_wifi_uri= {
    .uri       = "/setup/wifi",               // the address at which the resource can be found
    .method    = HTTP_POST,          // The HTTP method (HTTP_GET, HTTP_POST, ...)
    .handler   = setup_wifi_handle, // The function which process the request
    .user_ctx  = NULL               // Additional user data for context
};

static const httpd_uri_t setup_cloud_uri= {
    .uri       = "/setup/token",               // the address at which the resource can be found
    .method    = HTTP_POST,          // The HTTP method (HTTP_GET, HTTP_POST, ...)
    .handler   = setup_cloud_credentials, // The function which process the request
    .user_ctx  = NULL               // Additional user data for context
};

static const httpd_uri_t read_endpoint_uri= {
    .uri       = "/data",               // the address at which the resource can be found
    .method    = HTTP_GET,          // The HTTP method (HTTP_GET, HTTP_POST, ...)
    .handler   = read_endpoint_handle, // The function which process the request
    .user_ctx  = NULL               // Additional user data for context
};
