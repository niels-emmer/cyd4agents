// Durable event journal: the last CYD_EVENT_LOG_CAP events on SPIFFS, replayed at boot.
//
// One small file holds fixed-size binary records (no framing characters to escape), preceded by a
// 16-byte header: 8-byte magic, little-endian dropped count, little-endian last_seq (the highest seq
// ever written, so a boot with an unreadable record still continues seq), 4 reserved bytes. Records
// are appended synchronously (events are human-paced), read back by streaming so no large buffer is
// ever held, and compacted to the newest CYD_EVENT_LOG_COMPACT_KEEP records when the file is full.
//
// Plain stdio: the firmware's SPIFFS VFS and the host tests both provide it, so this module builds
// unchanged for device and host (tests open a temporary file path).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "events.h"

#define CYD_EVENT_LOG_CAP 64
#define CYD_EVENT_LOG_COMPACT_KEEP 32
#define CYD_EVENT_LOG_HEADER_SIZE 16
// seq + ts_ms + at + row_id(33) + kind(16) + data(41), little-endian, no padding.
#define CYD_EVENT_LOG_RECORD_SIZE 102

// Opens (or prepares to create) the journal at `path` and reads its header. Returns false when the
// path is unusable; the caller then keeps the RAM ring only.
bool cyd_event_log_open(const char *path);
// Disables the journal and forgets its state (tests, or a boot with no SPIFFS).
void cyd_event_log_close(void);
bool cyd_event_log_ready(void);
// Retained record count (0 when closed or the file is unusable).
uint32_t cyd_event_log_count(void);
// Events evicted from the journal by compaction since it was created.
uint32_t cyd_event_log_dropped(void);
// Highest seq written (from the header), used to keep seq monotonic across a reboot.
uint32_t cyd_event_log_last_seq(void);
// Appends one record. With CYD_EVENT_LOG_CAP records present the file is compacted to the newest
// CYD_EVENT_LOG_COMPACT_KEEP plus this one. Returns false on any I/O failure (the RAM ring keeps the
// event, and the caller falls back to it).
bool cyd_event_log_append(const cyd_event_t *event);

// Streams retained records oldest-first. `visit` returns false to stop early; true to continue.
// Returns the number of records handed to `visit` (0 on a closed/unreadable journal).
typedef bool (*cyd_event_log_visit_fn)(const cyd_event_t *event, void *ctx);
uint32_t cyd_event_log_visit(cyd_event_log_visit_fn visit, void *ctx);

// Record encoding, exposed for host tests. `out` needs CYD_EVENT_LOG_RECORD_SIZE bytes.
size_t cyd_event_log_encode(const cyd_event_t *event, uint8_t *out);
// False for a corrupt record (non-NUL-terminated field, oversize string).
bool cyd_event_log_decode(const uint8_t *in, cyd_event_t *out);
