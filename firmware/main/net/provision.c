#include "provision.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_serial_output.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ha.h"
#include "net/wifi.h"
#include "provision_json.h"

static const char *TAG = "provision";

#define NVS_NS "cyd"
#define KEY_TOKEN "api_token"

// The console line buffer. 1024 bytes because a browser setup form sends SSID + passphrase + HA URL
// + a ~200-character HA JWT + the device token in one JSON document; 256 truncated it mid-JSON.
#define CYD_PROV_LINE_MAX 1024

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

// The device API token: persisted in NVS and kept in memory so the bearer gate never reads NVS.
static bool store_token(const char *token) {
    const size_t len = strlen(token);
    if (len < 16 || len >= sizeof(s_token)) {
        ESP_LOGW(TAG, "api token needs 16..64 characters");
        return false;
    }
    if (store_string(KEY_TOKEN, token) != ESP_OK) {
        ESP_LOGE(TAG, "could not store api token");
        return false;
    }
    snprintf(s_token, sizeof(s_token), "%s", token);
    return true;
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

// `CYDPROV <json>`: the browser setup path. Every setting the form collects arrives in one line, is
// applied through the same store as the legacy lines, and is acknowledged without any value in the
// log — only which groups were written. The device then reboots so the browser can read the whole
// boot log (WiFi join, IP, HA) and see the provisioning take effect. Returns true: line consumed.
static bool handle_prov_json(const char *text) {
    // ~800 bytes, needed only while one CYDPROV line is being applied. Allocated per line and freed
    // below (or on the reboot path, which never returns) instead of reserved for the life of the
    // device; provisioning has no latency budget, so the allocation is harmless here.
    cyd_prov_request_t *request = malloc(sizeof(*request));
    if (request == NULL) {
        ESP_LOGE(TAG, "CYDPROV ignored: out of memory");
        return true;
    }
    const char *problem = cyd_prov_parse(text, strlen(text), request);
    if (problem != NULL) {
        ESP_LOGW(TAG, "CYDPROV rejected: %s", problem);
        free(request);
        return true;
    }

    bool wifi = false;
    if (request->has_ssid) {
        wifi = cyd_wifi_store_credentials(request->ssid, request->password) == ESP_OK;
        if (wifi) {
            ESP_LOGI(TAG, "wifi credentials stored (%u + %u chars)", (unsigned)strlen(request->ssid),
                     (unsigned)strlen(request->password));
        } else {
            ESP_LOGE(TAG, "could not store wifi credentials");
        }
    }

    bool ha = false;
    if (request->has_ha_url || request->has_ha_token) {
        const cyd_ha_config_result_t result = cyd_ha_config_set(
            request->has_ha_url ? request->ha_url : NULL,
            request->has_ha_token ? request->ha_token : NULL);
        ha = result.ok;
        // ha.c's messages name only the field, never the value (no token can leak through here).
        if (ha) {
            ESP_LOGI(TAG, "home assistant config stored");
        } else {
            ESP_LOGW(TAG, "home assistant config rejected: %s", result.error);
        }
    }

    bool token = false;
    if (request->has_device_token) {
        token = store_token(request->device_token);
    }
    free(request);

    // The ack the browser setup page waits for. Booleans only: no SSID, no password, no token.
    ESP_LOGI(TAG, "provisioned wifi=%d ha=%d token=%d", wifi ? 1 : 0, ha ? 1 : 0, token ? 1 : 0);
    // Give the UART time to drain the ack before the reboot cuts the console.
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return true;
}

bool cyd_provision_handle_line(const char *line) {
    if (strncmp(line, "CYDPROV ", 8) == 0) {
        return handle_prov_json(line + 8);
    }
    if (strcmp(line, "CYDRESTART") == 0) {
        ESP_LOGI(TAG, "restarting");
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
        return true;
    }
    if (strncmp(line, "CYDWIFI ", 8) == 0) {
        return cyd_wifi_handle_line(line);
    }
    if (strncmp(line, "CYDTOKEN ", 9) == 0) {
        const char *token = line + 9;
        if (store_token(token)) {
            ESP_LOGI(TAG, "api token stored (active after reboot)");
        }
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
//
// The poll period is 2 ms because the hardware RX FIFO is 128 bytes deep and fills in ~11 ms at
// 115200: a lazy 50 ms poll overran it and delivered a 300-byte `CYDPROV` line as shredded fragments
// (measured: 39 / 167 / 843-byte "lines", so a browser setup could never have completed). 2 ms keeps
// at most ~23 bytes in flight, and the task spends the rest of its time blocked.
//
// A line that overflows the buffer, or that carries a control byte, is discarded whole: parsing the
// tail of a truncated `CYDPROV` document could store a mangled SSID or half a token.
#define CYD_PROV_POLL_MS 2

static void provision_task(void *arg) {
    (void)arg;
    // The 1 KB line buffer exists only while a burst of bytes is arriving. Allocating it on the
    // first byte and releasing it at the end of the line keeps that DRAM available to HTTP and the
    // UI during the 99.999% of the device's life when nobody is provisioning. A failed allocation
    // discards the line (the same outcome as an over-long one) rather than touching a NULL buffer.
    char *line = NULL;
    size_t len = 0;
    bool discard = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CYD_PROV_POLL_MS));
        uint8_t byte = 0;
        while (esp_rom_output_rx_one_char(&byte) == 0) {
            if (byte == '\n' || byte == '\r') {
                if (discard) {
                    ESP_LOGW(TAG, "serial line discarded (too long or not printable)");
                } else if (len > 0) {
                    line[len] = '\0';
                    if (!cyd_provision_handle_line(line)) {
                        // Length only: an unrecognised line may still contain a credential, and this
                        // console is the one place a value must never appear.
                        ESP_LOGI(TAG, "ignored serial line (%u bytes)", (unsigned)len);
                    }
                }
                free(line);
                line = NULL;
                len = 0;
                discard = false;
                continue;
            }
            if (byte < 0x20) {
                // Bytes >= 0x80 are let through so a UTF-8 SSID reaches NVS as sent.
                discard = true;
                continue;
            }
            if (discard) {
                continue;
            }
            if (line == NULL) {
                line = malloc(CYD_PROV_LINE_MAX);
                if (line == NULL) {
                    ESP_LOGE(TAG, "serial line ignored: out of memory");
                    discard = true;
                    continue;
                }
            }
            if (len + 1 < CYD_PROV_LINE_MAX) {
                line[len++] = (char)byte;
            } else {
                discard = true;
            }
        }
    }
}

void cyd_provision_start(void) {
    // 8 KB: the task polls the FIFO and runs the CYDPROV handler. The line and request buffers are
    // transient heap allocations now, so this stack is headroom for NVS and HA calls rather than a
    // place to keep them.
    xTaskCreate(provision_task, "provision", 8192, NULL, 2, NULL);
}
