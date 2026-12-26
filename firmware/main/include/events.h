// Interaction state: event ring, one pending prompt, alerts, presence.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "model.h"

#define CYD_EVENT_RING 16
#define CYD_EVENT_ID_LEN 33
#define CYD_EVENT_KIND_LEN 16
#define CYD_EVENT_DATA_LEN 41
#define CYD_PROMPT_OPTIONS 4
#define CYD_PROMPT_OPTION_ID_LEN 17
#define CYD_PROMPT_OPTION_LABEL_LEN 25
#define CYD_PROMPT_QUESTION_LEN 129
#define CYD_AGENT_LEN 25
#define CYD_ALERTS_MAX 4
#define CYD_ALERT_TITLE_LEN 49
#define CYD_ALERT_BODY_LEN 97

typedef struct {
    uint32_t seq;
    uint32_t ts_ms;
    // Wall-clock stamp (UTC Unix epoch seconds) when the event was added; 0 while the clock is
    // unsynchronised. Serialised as `at` (omitted when 0) so events stay truthful across reboots.
    uint32_t at;
    char row_id[CYD_EVENT_ID_LEN];
    char kind[CYD_EVENT_KIND_LEN];
    char data[CYD_EVENT_DATA_LEN];
} cyd_event_t;

typedef struct {
    char id[CYD_PROMPT_OPTION_ID_LEN];
    char label[CYD_PROMPT_OPTION_LABEL_LEN];
    cyd_tone_t tone;
} cyd_prompt_option_t;

typedef struct {
    bool active;
    uint32_t id;
    char agent[CYD_AGENT_LEN];
    char question[CYD_PROMPT_QUESTION_LEN];
    int option_count;
    cyd_prompt_option_t options[CYD_PROMPT_OPTIONS];
    bool answered;
    char answer[CYD_PROMPT_OPTION_ID_LEN];
    bool replaced;
    bool urgent;
    uint32_t created_ms;
} cyd_prompt_t;

typedef struct {
    uint32_t id;
    char title[CYD_ALERT_TITLE_LEN];
    char body[CYD_ALERT_BODY_LEN];
    cyd_tone_t tone;
    bool sticky;
    uint32_t expires_ms;
    // Scheduled alerts (alert {at}): a slot is reserved immediately but stays invisible until the
    // wall clock reaches at_epoch (UTC seconds). timeout_ms is the lifetime once it becomes visible.
    bool visible;
    uint32_t at_epoch;
    uint32_t timeout_ms;
} cyd_alert_t;

typedef void (*cyd_events_notify_t)(bool from_lvgl);

void cyd_events_init(void);
// Attaches the durable event journal at `path` (a SPIFFS file on the device) and replays its
// retained events into the ring, continuing `seq` from the journal. Call after cyd_events_init and
// once the filesystem is mounted; returns false when the journal cannot be opened (ring only).
bool cyd_events_log_enable(const char *path);
// Starts the 500 ms housekeeping task (alert expiry, prompt lifetime, presence timeout, and the
// deferred event-journal flush).
void cyd_events_start(void);
// Appends any ring events not yet in the durable journal, in seq order. Called from the 500 ms
// housekeeping tick (and by host tests): an append is a SPIFFS write (and every 65th compacts the
// file), so it must never run on the LVGL task (I17). events_get merges un-flushed ring events, so
// reads stay immediate; a power cut can lose at most the last ~500 ms of events.
void cyd_events_flush(void);
// The UI registers here; events calls it (outside its own lock) when prompt/alert/presence change.
void cyd_events_set_notify(cyd_events_notify_t notify);

uint32_t cyd_events_add(const char *row_id, const char *kind, const char *data);
// Writes {"events":[...],"nextSeq":N,"dropped":N[,"more":true]} into `out`, oldest-first, for
// events with seq > `after` and (when `since` != 0) wall-clock `at` >= `since` (unsynced events are
// skipped by a `since` filter). One reply carries as many events as fit; `more` says to call again
// with afterSeq = the returned nextSeq. `dropped` counts events evicted from the retained history.
bool cyd_events_to_json(uint32_t after, uint32_t since, char *out, size_t cap, uint32_t *next_seq);
uint32_t cyd_events_next_seq(void);
uint32_t cyd_events_dropped(void);

uint32_t cyd_alerts_add(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                        bool sticky, uint32_t timeout_ms);
// Schedules an alert at `at_epoch` (UTC epoch seconds; 0 or a past/unsynced time shows it now).
// The id is returned immediately and works with dismiss (which also cancels a scheduled alert).
// It becomes visible, LED/banner included, once the housekeeping tick sees the wall clock reach it.
uint32_t cyd_alerts_add_at(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                           bool sticky, uint32_t timeout_ms, uint32_t at_epoch);
// One housekeeping step: activate scheduled alerts whose wall-clock time arrived and expire
// non-sticky visible ones. Runs every 500 ms from the tick task; exposed for host tests.
void cyd_alerts_tick(void);
bool cyd_alerts_dismiss(uint32_t id, bool from_lvgl);
int cyd_alerts_active(cyd_alert_t *out, int max);
bool cyd_alerts_to_json(char *out, size_t cap);

// Creates/replaces the pending prompt. Returns false when another request is already waiting.
bool cyd_prompt_ask(const char *agent, const char *question, const cyd_prompt_option_t *options,
                    int option_count, bool urgent, cyd_prompt_t *created, char *err, size_t err_cap);
// Waits for an answer to `prompt_id`. Fills `out` and timeout/replaced flags.
bool cyd_prompt_wait(uint32_t prompt_id, uint32_t timeout_ms, char *option, size_t option_cap,
                     bool *timed_out, bool *replaced, bool *cancelled);
bool cyd_prompt_cancel(uint32_t prompt_id, bool from_lvgl);
bool cyd_prompt_answer(uint32_t prompt_id, const char *option); // called from the UI
bool cyd_prompt_snapshot(cyd_prompt_t *out);

void cyd_presence_set(const char *agent, const char *state, const char *detail);
bool cyd_presence_text(char *out, size_t cap);

// Milliseconds since boot, for timeouts.
uint32_t cyd_events_now_ms(void);
