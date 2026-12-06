#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Starts WiFi station mode from credentials in NVS. Returns ESP_ERR_NOT_FOUND when none are stored,
// which is the normal first-boot state: provisioning happens over the serial line.
esp_err_t cyd_wifi_start(void);
bool cyd_wifi_connected(void);

// Dotted IPv4 address once joined, NULL before. Surfaced in the heartbeat so a host can find the
// device without catching the boot log.
const char *cyd_wifi_ip_string(void);

// Handles a provisioning line from the serial console: "CYDWIFI <ssid> <password>".
// Returns true when the line was consumed.
bool cyd_wifi_handle_line(const char *line);
