#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Coarse WiFi lifecycle, exposed so the status LED and diagnostics can tell "offline on purpose"
// from "reconnecting". Credentials absent is DISABLED, not an error state.
typedef enum {
    CYD_WIFI_DISABLED = 0,   // not started (no stored credentials, or start failed)
    CYD_WIFI_CONNECTING,     // started, association/IP not up; a backoff retry is pending
    CYD_WIFI_CONNECTED,      // got an IP
} cyd_wifi_state_t;

// Exponential reconnect backoff, capped at 30 s. Pure and host-tested
// (tests/test_status_wifi.c): 0 -> 2 s, then double, never above 30 s. Callers pass the previous
// value (0 when connected or before the first failure).
#define CYD_WIFI_BACKOFF_MIN_MS 2000u
#define CYD_WIFI_BACKOFF_MAX_MS 30000u

static inline uint32_t cyd_wifi_next_backoff_ms(uint32_t current) {
    if (current < CYD_WIFI_BACKOFF_MIN_MS) {
        return CYD_WIFI_BACKOFF_MIN_MS;
    }
    if (current >= CYD_WIFI_BACKOFF_MAX_MS) {
        return CYD_WIFI_BACKOFF_MAX_MS;
    }
    const uint32_t next = current * 2u;
    // Guard the multiply overflow and the cap in one place.
    if (next < current || next > CYD_WIFI_BACKOFF_MAX_MS) {
        return CYD_WIFI_BACKOFF_MAX_MS;
    }
    return next;
}

// Brings up lwIP (`esp_netif_init`) and the default event loop, unconditionally and at most once.
// This is deliberately separate from the station: the HTTP server opens a listening socket the
// moment it starts, and lwIP only exists after this call. When the init lived inside
// cyd_wifi_start() behind the credential check, an unprovisioned board reached httpd_start() with no
// TCP/IP stack, asserted in tcpip_send_msg_wait_sem ("invalid mbox"), aborted and rebooted every
// ~2.6 s. Call it before anything that can open a socket (F17).
esp_err_t cyd_net_init(void);
// True once cyd_net_init() has succeeded.
bool cyd_net_ready(void);

// Boot-order contract, pure and host-tested (tests/test_status_wifi.c): a socket may only be opened
// once the TCP/IP stack exists. Guards the server against a future reordering that would otherwise
// turn a missing esp_netif_init() into a reset loop instead of a refusal.
static inline bool cyd_boot_net_ok(bool net_initialised, bool socket_wanted) {
    return !socket_wanted || net_initialised;
}

// Starts WiFi station mode from credentials in NVS. Returns ESP_ERR_NOT_FOUND when none are stored,
// which is the normal first-boot state: provisioning happens over the serial line. The TCP/IP stack
// is initialised on the way, so an unprovisioned board still has a working network stack.
esp_err_t cyd_wifi_start(void);
bool cyd_wifi_connected(void);

// Current lifecycle state (see cyd_wifi_state_t).
cyd_wifi_state_t cyd_wifi_state(void);
// True once the station has been started with stored credentials.
bool cyd_wifi_started(void);
// Number of disconnects since the last successful IP; 0 while connected.
uint32_t cyd_wifi_retry_count(void);
// The most recent wifi_event_sta_disconnected reason code, or 0 before any disconnect.
int cyd_wifi_last_disconnect_reason(void);
// The backoff that will be used for the next retry, in milliseconds (0 while connected).
uint32_t cyd_wifi_backoff_ms(void);

// Dotted IPv4 address once joined, NULL before. Surfaced in the heartbeat so a host can find the
// device without catching the boot log.
const char *cyd_wifi_ip_string(void);

// The DHCP hostname announced on the STA netif (DHCP option 12). It is fixed and costs no heap; the
// router's lease (and local DNS, when the router registers it) can name the device `cyd4agents`.
#define CYD_WIFI_HOSTNAME "cyd4agents"
const char *cyd_wifi_hostname(void);

// The configured SSID (never the password). Empty string before credentials are loaded.
const char *cyd_wifi_ssid(void);

// Handles a provisioning line from the serial console: "CYDWIFI <ssid> <password>".
// Returns true when the line was consumed.
bool cyd_wifi_handle_line(const char *line);

// Field limits: a 32-character SSID is legal and must survive intact, and WPA2 allows a 63-character
// passphrase (64 with the raw-PSK form).
#define CYD_WIFI_SSID_MAX 32
#define CYD_WIFI_PASS_MAX 64

// Stores WiFi credentials in NVS (namespace `cyd`: `ssid`, `pass`) — the same path the legacy
// `CYDWIFI` line uses, and the one the `CYDPROV` JSON line calls too. Returns ESP_ERR_INVALID_ARG
// for an empty/oversize value rather than letting NVS accept something unusable. When the station
// has not started yet the in-memory copies are updated as well; once started a reboot applies them.
esp_err_t cyd_wifi_store_credentials(const char *ssid, const char *password);
