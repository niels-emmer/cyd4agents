#pragma once

#include "esp_err.h"

// Starts the device HTTP server on :80: /health (public), /mcp (JSON-RPC) and the /api/* mirror.
esp_err_t cyd_httpd_start(void);
