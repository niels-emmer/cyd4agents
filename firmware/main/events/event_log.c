// POSIX declarations (fileno/fsync) under the strict -std=c11 the simulator and host tests use.
#define _POSIX_C_SOURCE 200809L

#include "event_log.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"

static const char *TAG = "event_log";

static const char MAGIC[8] = {'C', 'Y', 'D', 'L', 'O', 'G', '1', '\0'};
#define PATH_LEN 128
// The record layout is part of the on-flash format: a growth of a field must fail the build, not
// silently shift the next field.
_Static_assert(sizeof(((cyd_event_t *)0)->row_id) == 33, "row_id must stay 33 bytes");
_Static_assert(sizeof(((cyd_event_t *)0)->kind) == 16, "kind must stay 16 bytes");
_Static_assert(sizeof(((cyd_event_t *)0)->data) == 41, "data must stay 41 bytes");
_Static_assert(4 + 4 + 4 + 33 + 16 + 41 == CYD_EVENT_LOG_RECORD_SIZE, "record size drifted");

static char s_path[PATH_LEN];
static bool s_ready;
static bool s_valid;       // the file (if any) carries our header and a whole record count
static uint32_t s_count;
static uint32_t s_dropped;
static uint32_t s_last_seq; // highest seq written (header copy: survives an unreadable record)

static void put_u32(uint8_t *dst, uint32_t value) {
    dst[0] = (uint8_t)(value & 0xffu);
    dst[1] = (uint8_t)((value >> 8) & 0xffu);
    dst[2] = (uint8_t)((value >> 16) & 0xffu);
    dst[3] = (uint8_t)((value >> 24) & 0xffu);
}

static uint32_t get_u32(const uint8_t *src) {
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

size_t cyd_event_log_encode(const cyd_event_t *event, uint8_t *out) {
    memset(out, 0, CYD_EVENT_LOG_RECORD_SIZE);
    put_u32(out, event->seq);
    put_u32(out + 4, event->ts_ms);
    put_u32(out + 8, event->at);
    memcpy(out + 12, event->row_id, 33);
    memcpy(out + 45, event->kind, 16);
    memcpy(out + 61, event->data, 41);
    return CYD_EVENT_LOG_RECORD_SIZE;
}

static bool copy_field(char *dst, size_t cap, const uint8_t *src) {
    // Every written field has a terminating NUL inside its fixed width; refuse anything else.
    const uint8_t *nul = memchr(src, '\0', cap);
    if (nul == NULL) {
        return false;
    }
    memcpy(dst, src, cap);
    return true;
}

bool cyd_event_log_decode(const uint8_t *in, cyd_event_t *out) {
    memset(out, 0, sizeof(*out));
    out->seq = get_u32(in);
    out->ts_ms = get_u32(in + 4);
    out->at = get_u32(in + 8);
    if (out->seq == 0) {
        return false; // seq 0 is never assigned; a zero is a corrupt record
    }
    if (!copy_field(out->row_id, sizeof(out->row_id), in + 12)) return false;
    if (!copy_field(out->kind, sizeof(out->kind), in + 45)) return false;
    if (!copy_field(out->data, sizeof(out->data), in + 61)) return false;
    return true;
}

bool cyd_event_log_open(const char *path) {
    cyd_event_log_close();
    if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(s_path)) {
        return false;
    }
    memcpy(s_path, path, strlen(path) + 1);
    s_ready = true;
    s_valid = true;
    s_count = 0;
    s_dropped = 0;
    s_last_seq = 0;

    FILE *file = fopen(s_path, "rb");
    if (file == NULL) {
        return true; // no journal yet: the first append creates it
    }
    uint8_t header[CYD_EVENT_LOG_HEADER_SIZE];
    const size_t got = fread(header, 1, sizeof(header), file);
    bool valid = got == sizeof(header) && memcmp(header, MAGIC, sizeof(MAGIC)) == 0;
    uint32_t dropped = 0;
    uint32_t last_seq = 0;
    uint32_t count = 0;
    if (valid) {
        dropped = get_u32(header + 8);
        last_seq = get_u32(header + 12);
        if (fseek(file, 0, SEEK_END) == 0) {
            const long size = ftell(file);
            if (size < CYD_EVENT_LOG_HEADER_SIZE ||
                (size - CYD_EVENT_LOG_HEADER_SIZE) % CYD_EVENT_LOG_RECORD_SIZE != 0 ||
                (uint32_t)((size - CYD_EVENT_LOG_HEADER_SIZE) / CYD_EVENT_LOG_RECORD_SIZE) >
                    CYD_EVENT_LOG_CAP) {
                valid = false;
            } else {
                count = (uint32_t)((size - CYD_EVENT_LOG_HEADER_SIZE) / CYD_EVENT_LOG_RECORD_SIZE);
            }
        }
    }
    fclose(file);
    if (!valid) {
        // A torn or foreign file is ignored; the next append rewrites it from scratch.
        ESP_LOGW(TAG, "ignoring unusable event journal");
        s_valid = false;
        return true;
    }
    s_count = count;
    s_dropped = dropped;
    s_last_seq = last_seq;
    return true;
}

void cyd_event_log_close(void) {
    s_path[0] = '\0';
    s_ready = false;
    s_valid = false;
    s_count = 0;
    s_dropped = 0;
    s_last_seq = 0;
}

bool cyd_event_log_ready(void) {
    return s_ready;
}

uint32_t cyd_event_log_count(void) {
    return s_count;
}

uint32_t cyd_event_log_dropped(void) {
    return s_dropped;
}

uint32_t cyd_event_log_last_seq(void) {
    return s_last_seq;
}

static bool write_header(FILE *file, uint32_t dropped, uint32_t last_seq) {
    uint8_t header[CYD_EVENT_LOG_HEADER_SIZE];
    memset(header, 0, sizeof(header));
    memcpy(header, MAGIC, sizeof(MAGIC));
    put_u32(header + 8, dropped);
    put_u32(header + 12, last_seq);
    return fwrite(header, 1, sizeof(header), file) == sizeof(header);
}

static void sync_close(FILE *file) {
    fflush(file);
    fsync(fileno(file));
    fclose(file);
}

// Writes a fresh journal containing the newest CYD_EVENT_LOG_COMPACT_KEEP records from `old`
// (already open for reading, positioned at the first kept record) followed by `event`, via a temp
// file and a rename. Returns true when the new file replaced the old one.
static bool rewrite_with_tail(FILE **old_io, long first_keep_offset, uint32_t dropped,
                              const cyd_event_t *event) {
    FILE *old = *old_io;
    char temp[PATH_LEN + 8];
    snprintf(temp, sizeof(temp), "%s.tmp", s_path);
    FILE *out = fopen(temp, "wb");
    if (out == NULL) {
        return false;
    }
    if (!write_header(out, dropped, event->seq) || fseek(old, first_keep_offset, SEEK_SET) != 0) {
        fclose(out);
        remove(temp);
        return false;
    }
    uint8_t buf[CYD_EVENT_LOG_RECORD_SIZE];
    bool ok = true;
    for (int i = 0; i < CYD_EVENT_LOG_COMPACT_KEEP && ok; i++) {
        if (fread(buf, 1, sizeof(buf), old) != sizeof(buf)) {
            ok = false;
            break;
        }
        ok = fwrite(buf, 1, sizeof(buf), out) == sizeof(buf);
    }
    if (ok) {
        uint8_t record[CYD_EVENT_LOG_RECORD_SIZE];
        cyd_event_log_encode(event, record);
        ok = fwrite(record, 1, sizeof(record), out) == sizeof(record);
    }
    sync_close(out);
    if (!ok) {
        remove(temp);
        return false;
    }
    // Prefer an atomic replace (SPIFFS rename over an existing file). Only if the filesystem refuses
    // that, close the old handle and fall back to remove + rename (a short window where no journal
    // exists), never removing a file that is still open.
    if (rename(temp, s_path) != 0) {
        fclose(old);
        *old_io = NULL;
        remove(s_path);
        if (rename(temp, s_path) != 0) {
            remove(temp);
            return false;
        }
    }
    return true;
}

// Creates a fresh journal with the header and one record (no existing journal, or an unusable file).
static bool write_fresh(const cyd_event_t *event) {
    FILE *file = fopen(s_path, "wb");
    if (file == NULL) {
        return false;
    }
    uint8_t record[CYD_EVENT_LOG_RECORD_SIZE];
    cyd_event_log_encode(event, record);
    bool ok = write_header(file, s_dropped, event->seq) &&
              fwrite(record, 1, sizeof(record), file) == sizeof(record);
    sync_close(file);
    if (!ok) {
        remove(s_path);
        return false;
    }
    s_valid = true;
    s_count = 1;
    s_last_seq = event->seq;
    return true;
}

bool cyd_event_log_append(const cyd_event_t *event) {
    if (!s_ready || event == NULL) {
        return false;
    }
    uint8_t record[CYD_EVENT_LOG_RECORD_SIZE];
    cyd_event_log_encode(event, record);

    if (!s_valid || s_count == 0) {
        return write_fresh(event);
    }

    if (s_count < CYD_EVENT_LOG_CAP) {
        // Append the record first, then stamp the header's last_seq: a power cut between the two
        // leaves a record the boot replay still finds (seq continuity is derived from both).
        FILE *file = fopen(s_path, "r+b");
        if (file == NULL) {
            return false;
        }
        bool ok = fseek(file, 0, SEEK_END) == 0 &&
                  fwrite(record, 1, sizeof(record), file) == sizeof(record);
        if (ok) {
            uint8_t last[4];
            put_u32(last, event->seq);
            ok = fseek(file, 8 + 4, SEEK_SET) == 0 && fwrite(last, 1, sizeof(last), file) == 4;
        }
        sync_close(file);
        if (!ok) {
            return false;
        }
        s_count++;
        s_last_seq = event->seq;
        return true;
    }

    // Full: compact to the newest CYD_EVENT_LOG_COMPACT_KEEP records plus this one. A failure keeps
    // the previous journal intact (still readable) and is retried on the next event.
    FILE *old = fopen(s_path, "rb");
    if (old == NULL) {
        ESP_LOGW(TAG, "cannot open journal for compaction");
        return false;
    }
    const uint32_t evicted = s_count - CYD_EVENT_LOG_COMPACT_KEEP;
    const long first_keep_offset =
        (long)CYD_EVENT_LOG_HEADER_SIZE + (long)evicted * CYD_EVENT_LOG_RECORD_SIZE;
    const bool replaced = rewrite_with_tail(&old, first_keep_offset, s_dropped + evicted, event);
    if (old != NULL) {
        fclose(old);
    }
    if (!replaced) {
        ESP_LOGW(TAG, "journal compaction failed; keeping the previous journal");
        return false;
    }
    s_dropped += evicted;
    s_count = CYD_EVENT_LOG_COMPACT_KEEP + 1;
    s_last_seq = event->seq;
    return true;
}

uint32_t cyd_event_log_visit(cyd_event_log_visit_fn visit, void *ctx) {
    if (!s_ready || !s_valid || visit == NULL) {
        return 0;
    }
    FILE *file = fopen(s_path, "rb");
    if (file == NULL) {
        return 0;
    }
    uint8_t header[CYD_EVENT_LOG_HEADER_SIZE];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, MAGIC, sizeof(MAGIC)) != 0) {
        fclose(file);
        return 0;
    }
    uint32_t visited = 0;
    uint8_t record[CYD_EVENT_LOG_RECORD_SIZE];
    while (fread(record, 1, sizeof(record), file) == sizeof(record)) {
        cyd_event_t event;
        if (!cyd_event_log_decode(record, &event)) {
            break;
        }
        visited++;
        if (!visit(&event, ctx)) {
            break;
        }
    }
    fclose(file);
    return visited;
}
