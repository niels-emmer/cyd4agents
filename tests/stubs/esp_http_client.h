// Host-test stand-in for the ESP-IDF HTTP client. The HA pure helpers (validation, parse, format)
// need ha.c to compile, but no test performs a network call; every request fails.
#pragma once

#include "esp_err.h"

typedef void *esp_http_client_handle_t;

typedef enum {
    HTTP_METHOD_GET = 0,
    HTTP_METHOD_POST = 1,
} esp_http_client_method_t;

typedef struct {
    const char *url;
    int timeout_ms;
    esp_http_client_method_t method;
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key,
                                     const char *value);
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len);
esp_err_t esp_http_client_perform(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
int esp_http_client_read_response(esp_http_client_handle_t client, char *buffer, int len);
void esp_http_client_cleanup(esp_http_client_handle_t client);
