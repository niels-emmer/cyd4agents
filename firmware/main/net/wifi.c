#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "wifi";

#define NVS_NAMESPACE "cyd"
#define KEY_SSID "ssid"
#define KEY_PASS "pass"

static volatile bool s_connected;
static esp_timer_handle_t s_retry_timer;
static uint32_t s_backoff_ms;
static volatile bool s_started;
static volatile cyd_wifi_state_t s_state = CYD_WIFI_DISABLED;
static volatile uint32_t s_retry_count;
static volatile int s_last_reason;
static bool s_net_ready;
static char s_ssid[33];
static char s_ip[16] = "0.0.0.0";
static char s_password[65];

// Idempotent: esp_netif_init() and the default event loop both exist at most once, and the HTTP
// server, the HA client and the station all assume they are there. Safe to call with or without
// credentials.
esp_err_t cyd_net_init(void) {
    if (s_net_ready) {
        return ESP_OK;
    }
    esp_err_t result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(result));
        return result;
    }
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop create failed: %s", esp_err_to_name(result));
        return result;
    }
    s_net_ready = true;
    ESP_LOGI(TAG, "tcp/ip stack ready");
    return ESP_OK;
}

bool cyd_net_ready(void) {
    return s_net_ready;
}

static void retry_connect(void *arg) {
    (void)arg;
    if (!s_started) {
        return;
    }
    esp_wifi_connect();
}

bool cyd_wifi_connected(void) {
    return s_connected;
}

cyd_wifi_state_t cyd_wifi_state(void) {
    return s_state;
}

bool cyd_wifi_started(void) {
    return s_started;
}

uint32_t cyd_wifi_retry_count(void) {
    return s_retry_count;
}

int cyd_wifi_last_disconnect_reason(void) {
    return s_last_reason;
}

uint32_t cyd_wifi_backoff_ms(void) {
    return s_backoff_ms;
}

const char *cyd_wifi_ip_string(void) {
    return s_connected ? s_ip : NULL;
}

const char *cyd_wifi_hostname(void) {
    return CYD_WIFI_HOSTNAME;
}

const char *cyd_wifi_ssid(void) {
    return s_ssid;
}

static void apply_config(void) {
    wifi_config_t config = {0};
    // A 32-character SSID is legal and must survive intact: clamping to size-1 silently renamed it.
    const size_t ssid_len = strlen(s_ssid) <= sizeof(config.sta.ssid) ? strlen(s_ssid) : sizeof(config.sta.ssid);
    const size_t pass_len = strlen(s_password) <= sizeof(config.sta.password) ? strlen(s_password) : sizeof(config.sta.password);
    memcpy(config.sta.ssid, s_ssid, ssid_len);
    memcpy(config.sta.password, s_password, pass_len);
    // Permissive on purpose: pinning WPA2_PSK makes a WPA3-only or open AP fail with the same reason
    // code as a wrong password, which is exactly the ambiguity that cost time here.
    config.sta.threshold.authmode = WIFI_AUTH_OPEN;
    // Announce WPA3/PMF support rather than only WPA2-PSK: a mixed-mode AP that requires PMF drops a
    // plain WPA2 station with reason 2, the same code as a bad password.
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        s_state = CYD_WIFI_CONNECTING;
        esp_wifi_connect();
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        s_state = CYD_WIFI_CONNECTING;
        const wifi_event_sta_disconnected_t *event = (const wifi_event_sta_disconnected_t *)data;
        s_last_reason = event->reason;
        s_retry_count++;
        // The reason code is the whole diagnosis: 15 = 4-way handshake timeout (wrong password),
        // 201 = no AP with that SSID (5 GHz-only APs look identical), 205 = AP refuses us.
        ESP_LOGW(TAG, "disconnect reason=%d ssid=\"%s\" retry=%u", event->reason, s_ssid,
                 (unsigned)s_retry_count);
        // Back off: retrying every 2 s makes many APs treat us as an attack and reject auth again,
        // which is indistinguishable from a wrong password. Cap at 30 s, and schedule rather than
        // vTaskDelay here — this runs on the system event task, where a 30 s sleep stalls every
        // other event including the IP assignment we need next. The timer callback only calls
        // esp_wifi_connect(), so the system event task is never blocked.
        s_backoff_ms = cyd_wifi_next_backoff_ms(s_backoff_ms);
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, (uint64_t)s_backoff_ms * 1000);
        ESP_LOGW(TAG, "reconnect in %u ms", (unsigned)s_backoff_ms);
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)data;
        s_connected = true;
        s_state = CYD_WIFI_CONNECTED;
        s_backoff_ms = 0;
        s_retry_count = 0;
        s_last_reason = 0;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "joined \"%s\" ip=" IPSTR " http://" IPSTR "/mcp", s_ssid,
                 IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.ip));
    }
}

static esp_err_t load_credentials(void) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t ssid_len = sizeof(s_ssid);
    size_t pass_len = sizeof(s_password);
    const bool have_ssid = nvs_get_str(handle, KEY_SSID, s_ssid, &ssid_len) == ESP_OK && s_ssid[0] != '\0';
    const bool have_pass = nvs_get_str(handle, KEY_PASS, s_password, &pass_len) == ESP_OK;
    nvs_close(handle);
    // Length, never the password: enough to spot a credential mangled by the lossy serial link, which
    // is the failure this line exists to make visible.
    if (have_ssid && have_pass) {
        ESP_LOGI(TAG, "credentials loaded: ssid=\"%s\" passlen=%u", s_ssid,
                 (unsigned)strlen(s_password));
    }
    return have_ssid && have_pass ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t cyd_wifi_store_credentials(const char *ssid, const char *password) {
    if (ssid == NULL || password == NULL || ssid[0] == '\0' || strlen(ssid) > CYD_WIFI_SSID_MAX ||
        strlen(password) > CYD_WIFI_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        return result;
    }
    result = nvs_set_str(handle, KEY_SSID, ssid);
    if (result == ESP_OK) {
        result = nvs_set_str(handle, KEY_PASS, password);
    }
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    if (result != ESP_OK) {
        return result;
    }
    // Before the station starts the in-memory copy is the one cyd_wifi_start() will use, so keep it
    // in step with NVS. Once started, only a reboot applies the new credentials (deliberately: a
    // reboot is predictable, and re-associating mid-session would drop the HTTP server).
    if (!s_started) {
        snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
        snprintf(s_password, sizeof(s_password), "%s", password);
    }
    return ESP_OK;
}

esp_err_t cyd_wifi_start(void) {
    // The stack comes up before the credential check, so "no credentials" never leaves the device
    // without lwIP (F17).
    const esp_err_t net = cyd_net_init();
    if (net != ESP_OK) {
        return net;
    }
    if (load_credentials() != ESP_OK) {
        ESP_LOGW(TAG, "no credentials in NVS");
        ESP_LOGW(TAG, "no credentials stored; provision over serial: CYDWIFI <ssid> <password>");
        return ESP_ERR_NOT_FOUND;
    }

    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();
    if (sta_netif != NULL) {
        // DHCP option 12. Set on the STA netif before the station starts, so the request carries the
        // name and the router's lease (and local DNS, where the router registers it) shows
        // `cyd4agents`. Non-fatal on purpose: a router that ignores the option only costs the name.
        const esp_err_t hostname_result = esp_netif_set_hostname(sta_netif, CYD_WIFI_HOSTNAME);
        if (hostname_result != ESP_OK) {
            ESP_LOGW(TAG, "could not set DHCP hostname \"%s\": %s", CYD_WIFI_HOSTNAME,
                     esp_err_to_name(hostname_result));
        }
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    if (s_retry_timer == NULL) {
        const esp_timer_create_args_t timer_args = {
            .callback = retry_connect,
            .name = "wifi-retry",
        };
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_retry_timer));
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    apply_config();
    ESP_ERROR_CHECK(esp_wifi_start());
    s_started = true;
    s_state = CYD_WIFI_CONNECTING;
    ESP_LOGI(TAG, "station started for \"%s\" host=\"%s\" (%u chars of password)", s_ssid,
             CYD_WIFI_HOSTNAME, (unsigned)strlen(s_password));
    return ESP_OK;
}

bool cyd_wifi_handle_line(const char *line) {
    if (strncmp(line, "CYDWIFI ", 8) != 0) {
        return false;
    }
    const char *ssid = line + 8;
    const char *space = strchr(ssid, ' ');
    if (space == NULL || space == ssid) {
        ESP_LOGW(TAG, "usage: CYDWIFI <ssid> <password>");
        return true;
    }
    const size_t ssid_len = (size_t)(space - ssid);
    const char *password = space + 1;
    char ssid_copy[33] = {0};
    if (ssid_len >= sizeof(ssid_copy)) {
        ESP_LOGW(TAG, "ssid too long");
        return true;
    }
    memcpy(ssid_copy, ssid, ssid_len);
    if (cyd_wifi_store_credentials(ssid_copy, password) != ESP_OK) {
        ESP_LOGE(TAG, "could not store credentials");
        return true;
    }
    ESP_LOGI(TAG, "credentials stored for \"%s\" (reboot to join)", ssid_copy);
    return true;
}
