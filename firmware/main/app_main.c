#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "capture.h"
#include "clock.h"
#include "display/display.h"
#include "display_policy.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ha.h"
#include "httpd.h"
#include "model.h"
#include "provision.h"
#include "net/wifi.h"
#include "nvs_flash.h"
#include "screen_store.h"
#include "status/status.h"
#include "touch/touch.h"
#include "ui.h"

static const char *TAG = "cyd";

// Events (prompt/alert/presence changes) redraw the panel; from_lvgl says the callback is already
// inside the LVGL lock.
static void events_notify(bool from_lvgl) {
    cyd_ui_sync(from_lvgl);
}

static void refresh_status(void) {
    cyd_ui_status_t status = {0};
    status.wifi = cyd_wifi_connected();
    const char *ip = cyd_wifi_ip_string();
    if (ip != NULL) {
        snprintf(status.ip, sizeof(status.ip), "%s", ip);
    }
    status.ha = cyd_ha_connected();
    snprintf(status.hostname, sizeof(status.hostname), "%s", cyd_wifi_hostname());
    status.heap_kb = (int)(heap_caps_get_free_size(MALLOC_CAP_8BIT) / 1024);
    status.free_block_kb = (int)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024);
    status.uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000LL);
    snprintf(status.fw, sizeof(status.fw), "%s", CYD_FW_VERSION);
    const char *ssid = cyd_wifi_ssid();
    if (ssid != NULL) {
        snprintf(status.ssid, sizeof(status.ssid), "%s", ssid);
    }
    const cyd_ha_config_t ha_config = cyd_ha_config_get();
    snprintf(status.ha_url, sizeof(status.ha_url), "%s", ha_config.url);
    status.tz_offset_min = cyd_display_policy_get().tz_offset_min;
    cyd_ui_set_status(&status);
    // Start SNTP only once the station has an IP: initialising before DHCP makes the first request
    // fail and wait for the retry interval. Idempotent; called from the heartbeat task.
    if (status.wifi) {
        cyd_clock_start();
    }
}

// One periodic fact: the panel is alive, on the network, and how much DRAM is left. The boot log
// prints the same line so a serial capture is enough to diagnose a device that never joins WiFi.
static void heartbeat_task(void *arg) {
    (void)arg;
    uint32_t ticks = 0;
    for (;;) {
        refresh_status();
        // Quiet hours / day-night theme: computes from the wall clock and applies only on a change.
        cyd_display_policy_apply();
        if (!cyd_app_showing_welcome()) {
            const char *ip = cyd_wifi_ip_string();
            if (ip != NULL) {
                cyd_model_set_row_value("wifi", ip, CYD_TONE_OK);
            } else {
                cyd_model_set_row_value("wifi", "offline", CYD_TONE_ERR);
            }
            char heap[16];
            snprintf(heap, sizeof(heap), "%uK",
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_8BIT) / 1024));
            cyd_model_set_row_value("heap", heap, CYD_TONE_MUTED);
        }
        cyd_ui_sync(false);
        if (ticks++ % 3 == 0) {
            ESP_LOGI(TAG, "alive uptime=%lus heap=%u free_block=%u wifi=%s ha=%s rev=%lu",
                     (unsigned long)(esp_timer_get_time() / 1000000),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                     cyd_wifi_ip_string() != NULL ? cyd_wifi_ip_string() : "down",
                     cyd_ha_connected() ? "up" : "down", (unsigned long)cyd_model_rev());
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "cyd4agents %s boot", CYD_FW_VERSION);

    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs);

    ESP_ERROR_CHECK(cyd_display_init());
    ESP_ERROR_CHECK(cyd_touch_init());
    cyd_touch_attach(cyd_display_get());
    cyd_capture_init(cyd_display_get());
    cyd_status_init();
    // Load the display policy (and create its mutex) before any task exists, so the heartbeat and
    // an HTTP request can never race the first lazy load.
    (void)cyd_display_policy_get();

    cyd_token_init();
    cyd_model_init();
    cyd_events_init();
    cyd_ha_start();
    cyd_screen_store_init();
    // SPIFFS is mounted now: attach the durable event journal and replay its retained events, so a
    // tap while no agent was listening survives a reboot and carries a wall-clock stamp once synced.
    if (cyd_screen_store_ready()) {
        cyd_events_log_enable("/spiffs/events.log");
    }
    // The housekeeping task (alerts, timers, journal flush) starts only after the journal replay,
    // so no event can be added and then wiped by the replay's ring reset.
    cyd_events_start();

    cyd_ui_init();
    cyd_app_register_ui();
    cyd_events_set_notify(events_notify);
    refresh_status();
    cyd_provision_start();

    // Offline first: restore the cached screen before the network exists, otherwise show the
    // compiled welcome screen. A fresh board is never a black rectangle.
    //
    // The document is read once and never again, so reserving 4 KB of permanent .bss for it costs
    // every request DRAM for a buffer used only here. Allocate it for the restore and free it
    // immediately. Failure mode: if the allocation fails, `cached` is NULL, the load is skipped and
    // the compiled welcome screen is shown, so boot still succeeds (I7) on a board with no heap.
    enum { BOOT_CACHE_BYTES = 4096 };
    char *cached = malloc(BOOT_CACHE_BYTES);
    size_t cached_len = 0;
    char err[128] = "";
    if (cached != NULL && cyd_screen_store_load(cached, BOOT_CACHE_BYTES, &cached_len) == ESP_OK &&
        cyd_model_set_json(cached, cached_len, err, sizeof(err)) == ESP_OK) {
        ESP_LOGI(TAG, "restored cached screen rev=%lu", (unsigned long)cyd_model_rev());
        cyd_ui_sync(false);
    } else {
        cyd_app_show_welcome(false);
    }
    free(cached);
    cyd_status_set(CYD_STATUS_IDLE);

    // The TCP/IP stack before anything that can open a socket. It used to be initialised inside
    // cyd_wifi_start() *after* the credential check, so an unprovisioned board started the HTTP
    // server with no lwIP, asserted in tcpip_send_msg_wait_sem ("invalid mbox") and rebooted every
    // ~2.6 s (F17). A fresh board is a working local display, not a reset loop.
    ESP_ERROR_CHECK(cyd_net_init());

    // WiFi is optional: with no stored credentials the panel still works as a local display, and the
    // station is simply not started. The HTTP server is always started: it costs nothing while there
    // is no interface, and it is listening the moment WiFi joins.
    const esp_err_t wifi = cyd_wifi_start();
    cyd_httpd_start();
    // The HA poller needs a station; without stored credentials the panel stays a local display and
    // message timestamps stay unset (SNTP starts from refresh_status once WiFi has an IP).
    if (wifi == ESP_OK) {
        cyd_ha_poll_start();
    }

    xTaskCreate(heartbeat_task, "heartbeat", 4096, NULL, 1, NULL);
}
