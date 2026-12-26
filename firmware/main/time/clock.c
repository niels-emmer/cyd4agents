// SNTP wall-clock sync. The model reads cyd_clock_epoch() to stamp message rows; host tests use the
// stub in tests/stubs/stubs.c instead of this file.
#include "clock.h"

#if defined(ESP_PLATFORM)

#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"

static const char *TAG = "clock";
static bool s_started;

static void on_time_sync(struct timeval *tv) {
    if (tv != NULL) {
        ESP_LOGI(TAG, "wall clock synced epoch=%ld", (long)tv->tv_sec);
    }
}

esp_err_t cyd_clock_start(void) {
    if (s_started) {
        return ESP_OK;
    }
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.sync_cb = on_time_sync;
    const esp_err_t err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sntp init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_started = true;
    ESP_LOGI(TAG, "sntp started (pool.ntp.org)");
    return ESP_OK;
}

uint32_t cyd_clock_epoch(void) {
    const time_t now = time(NULL);
    return (int64_t)now >= (int64_t)CYD_CLOCK_MIN_EPOCH ? (uint32_t)now : 0;
}

bool cyd_clock_synced(void) {
    return cyd_clock_epoch() != 0;
}

#endif
