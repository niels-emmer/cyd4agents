#pragma once

#include <stdbool.h>

// Serial console provisioning (115200 baud, shares UART0 with the log):
//   CYDPROV {"ssid":…,"password":…,"ha_url":…,"ha_token":…,"device_token":…}
//       One JSON object, any subset, at least one field; spaces in the SSID or passphrase are fine.
//       Stores everything with the same NVS path as the lines below, prints a non-secret
//       `provisioned wifi=<0/1> ha=<0/1> token=<0/1>` and reboots so the caller can read the boot log.
//   CYDRESTART
//       Print `restarting` and reboot.
//   CYDWIFI <ssid> <password>      legacy space-separated form (no spaces in either value)
//   CYDHA <base-url> <long-lived-token>
//   CYDTOKEN <device-api-token>
void cyd_provision_start(void);

// Handles one complete console line; returns true when the line was consumed.
bool cyd_provision_handle_line(const char *line);

// Loads (or generates and stores) the device API bearer token.
void cyd_token_init(void);
const char *cyd_token_get(void);
