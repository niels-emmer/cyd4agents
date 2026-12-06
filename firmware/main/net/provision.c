#include "provision.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_serial_output.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "net/wifi.h"

static const char *TAG = "provision";

#define NVS_NS "cyd"
#define KEY_TOKEN "api_token"

static char s_token[65];

static esp_err_t store_string(const char *key, const char *value) {
    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NS, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        return result;
    }
    result = nvs_set_str(handle, key, value);
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    return result;
}

static bool load_string(const char *key, char *out, size_t cap) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NS, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t len = cap;
    const bool ok = nvs_get_str(handle, key, out, &len) == ESP_OK && out[0] != '\0';
    nvs_close(handle);
    return ok;
}

void cyd_token_init(void) {
    if (load_string(KEY_TOKEN, s_token, sizeof(s_token))) {
        ESP_LOGI(TAG, "api token loaded");
        return;
    }
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    for (int i = 0; i < (int)sizeof(bytes); i++) {
        snprintf(s_token + i * 2, 3, "%02x", bytes[i]);
    }
    store_string(KEY_TOKEN, s_token);
    // Printed once, on the serial console, so the owner can copy it into an agent config. The token
    // is never written to a screen document or a prompt.
    ESP_LOGW(TAG, "generated api token: %s", s_token);
}

const char *cyd_token_get(void) {
    return s_token;
}

bool cyd_provision_handle_line(const char *line) {
    if (strncmp(line, "CYDWIFI ", 8) == 0) {
        return cyd_wifi_handle_line(line);
    }
    if (strncmp(line, "CYDTOKEN ", 9) == 0) {
        const char *token = line + 9;
        if (strlen(token) < 16 || strlen(token) >= sizeof(s_token)) {
            ESP_LOGW(TAG, "CYDTOKEN needs 16..64 characters");
            return true;
        }
        if (store_string(KEY_TOKEN, token) != ESP_OK) {
            ESP_LOGE(TAG, "could not store api token");
            return true;
        }
        snprintf(s_token, sizeof(s_token), "%s", token);
        ESP_LOGI(TAG, "api token stored (active after reboot)");
        return true;
    }
    if (strncmp(line, "CYDHA ", 6) == 0) {
        const char *rest = line + 6;
        const char *space = strchr(rest, ' ');
        if (space == NULL || space == rest) {
            ESP_LOGW(TAG, "usage: CYDHA <base-url> <long-lived-token>");
            return true;
        }
        char url[97];
        const size_t url_len = (size_t)(space - rest);
        if (url_len >= sizeof(url)) {
            ESP_LOGW(TAG, "home assistant url too long");
            return true;
        }
        memcpy(url, rest, url_len);
        url[url_len] = '\0';
        const char *token = space + 1;
        if (*token == '\0') {
            ESP_LOGW(TAG, "CYDHA needs a token after the url");
            return true;
        }
        if (store_string("ha_url", url) != ESP_OK || store_string("ha_token", token) != ESP_OK) {
            ESP_LOGE(TAG, "could not store home assistant config");
            return true;
        }
        ESP_LOGI(TAG, "home assistant config stored (reboot to use)");
        return true;
    }
    return false;
}

// The console driver owns UART0 and its RX ring is not ours to read, so the ROM FIFO is polled
// directly (the same approach the prior firmware used). Console logging is unaffected.
static void provision_task(void *arg) {
    (void)arg;
    char line[256];
    size_t len = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        uint8_t byte = 0;
        while (esp_rom_output_rx_one_char(&byte) == 0) {
            if (byte == '\n' || byte == '\r') {
                if (len > 0) {
                    line[len] = '\0';
                    if (!cyd_provision_handle_line(line)) {
                        ESP_LOGI(TAG, "ignored serial line (%.24s)", line);
                    }
                    len = 0;
                }
                continue;
            }
            if (byte < 0x20 || byte > 0x7e) {
                len = 0;
                continue;
            }
            if (len + 1 < sizeof(line)) {
                line[len++] = (char)byte;
            } else {
                len = 0;
            }
        }
    }
}

void cyd_provision_start(void) {
    xTaskCreate(provision_task, "provision", 4096, NULL, 2, NULL);
}
