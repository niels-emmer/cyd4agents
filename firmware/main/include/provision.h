#pragma once

#include <stdbool.h>

// Serial console provisioning (115200 baud, shares UART0 with the log):
//   CYDWIFI <ssid> <password>
//   CYDHA <base-url> <long-lived-token>
//   CYDTOKEN <device-api-token>
void cyd_provision_start(void);

// Loads (or generates and stores) the device API bearer token.
void cyd_token_init(void);
const char *cyd_token_get(void);
