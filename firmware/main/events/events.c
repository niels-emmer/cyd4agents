#include "events.h"

#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "event_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "events";

#define PROMPT_MAX_LIFETIME_MS (5 * 60 * 1000)
#define PRESENCE_MAX_AGE_MS (60 * 1000)

// After the last waiter gives up (an ask/wait_for_answer times out) the prompt is held for a short
// grace so a follow-up wait_for_answer can still attach. With no waiter for this long it is
// dismissed and a "prompt_expired" event is emitted, so a timed-out ask does not leave a modal up.
#define PROMPT_NO_WAITER_GRACE_MS (10 * 1000)

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_answer_sem;
static cyd_events_notify_t s_notify;

static cyd_event_t s_ring[CYD_EVENT_RING];
static uint32_t s_next_seq = 1;
// Highest seq confirmed in the durable journal; ring events above it are flushed by the tick task.
static uint32_t s_journal_seq;
static uint32_t s_journal_warn_ms;
static uint32_t s_dropped;
static uint32_t s_front; // number of writes; index of the oldest is front % RING

static cyd_prompt_t s_prompt;
static uint32_t s_prompt_next_id = 1;
static uint32_t s_replaced_id;
static bool s_waiting;
static bool s_grace_armed;
static uint32_t s_grace_deadline_ms;

static cyd_alert_t s_alerts[CYD_ALERTS_MAX];
static uint32_t s_alert_next_id = 1;

static char s_presence_agent[CYD_AGENT_LEN];
static char s_presence_state[CYD_AGENT_LEN];
static char s_presence_detail[41];
static uint32_t s_presence_ms;

static void lock(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void unlock(void) {
    xSemaphoreGive(s_lock);
}

static void notify(bool from_lvgl) {
    if (s_notify != NULL) {
        s_notify(from_lvgl);
    }
}

uint32_t cyd_events_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
}

void cyd_events_set_notify(cyd_events_notify_t notify_cb) {
    s_notify = notify_cb;
}

void cyd_events_init(void) {
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        s_answer_sem = xSemaphoreCreateBinary();
    }
    memset(s_ring, 0, sizeof(s_ring));
    memset(&s_prompt, 0, sizeof(s_prompt));
    s_replaced_id = 0;
    s_waiting = false;
    s_grace_armed = false;
    s_grace_deadline_ms = 0;
    memset(s_alerts, 0, sizeof(s_alerts));
    s_presence_agent[0] = '\0';
    s_presence_state[0] = '\0';
    s_presence_detail[0] = '\0';
    // A fresh init is ring-only until a journal is attached (cyd_events_log_enable).
    cyd_event_log_close();
    memset(s_ring, 0, sizeof(s_ring));
    s_next_seq = 1;
    s_journal_seq = 0;
    s_journal_warn_ms = 0;
    s_dropped = 0;
    s_front = 0;
}

typedef struct {
    uint32_t index;
    uint32_t last_seq;
} replay_ctx_t;

static bool replay_visit(const cyd_event_t *event, void *ctx) {
    replay_ctx_t *replay = (replay_ctx_t *)ctx;
    s_ring[replay->index % CYD_EVENT_RING] = *event;
    replay->index++;
    if (event->seq > replay->last_seq) {
        replay->last_seq = event->seq;
    }
    return true;
}

bool cyd_events_log_enable(const char *path) {
    lock();
    memset(s_ring, 0, sizeof(s_ring));
    s_front = 0;
    s_dropped = 0;
    s_next_seq = 1;
    if (!cyd_event_log_open(path)) {
        unlock();
        return false;
    }
    replay_ctx_t replay = {0, 0};
    const uint32_t count = cyd_event_log_visit(replay_visit, &replay);
    s_front = count;
    // Continue seq after the highest seq either the records or the header last_seq carry, so a
    // partially unreadable journal does not renumber events back to 1.
    uint32_t last_seq = cyd_event_log_last_seq();
    if (replay.last_seq > last_seq) {
        last_seq = replay.last_seq;
    }
    if (last_seq >= s_next_seq) {
        s_next_seq = last_seq + 1;
    }
    s_journal_seq = last_seq;
    s_dropped = cyd_event_log_dropped();
    unlock();
    ESP_LOGI(TAG, "event journal replayed: %lu records, next seq %lu", (unsigned long)count,
             (unsigned long)s_next_seq);
    return true;
}

uint32_t cyd_events_add(const char *row_id, const char *kind, const char *data) {
    lock();
    cyd_event_t *event = &s_ring[s_front % CYD_EVENT_RING];
    event->seq = s_next_seq++;
    event->ts_ms = cyd_events_now_ms();
    event->at = cyd_clock_epoch();
    copy_str(event->row_id, sizeof(event->row_id), row_id != NULL ? row_id : "");
    copy_str(event->kind, sizeof(event->kind), kind != NULL ? kind : "tap");
    copy_str(event->data, sizeof(event->data), data != NULL ? data : "");
    const uint32_t seq = event->seq;
    // With a journal attached the ring is only the hot copy: dropping out of it is not a loss.
    if (s_front >= CYD_EVENT_RING && !cyd_event_log_ready()) {
        s_dropped++;
    }
    s_front++;
    // The journal write is deferred to the housekeeping tick (cyd_events_flush): events are added
    // from the LVGL tap path, and a SPIFFS write (plus a full-file compaction every 65th event)
    // must never run there (I17). events_get merges the un-flushed ring events.
    unlock();
    ESP_LOGI(TAG, "event seq=%lu row=%s kind=%s", (unsigned long)seq,
             row_id != NULL ? row_id : "", kind != NULL ? kind : "");
    return seq;
}

void cyd_events_flush(void) {
    lock();
    if (!cyd_event_log_ready()) {
        unlock();
        return;
    }
    const uint32_t count = s_front < CYD_EVENT_RING ? s_front : CYD_EVENT_RING;
    const uint32_t start = s_front - count;
    for (uint32_t i = start; i < s_front; i++) {
        const cyd_event_t *event = &s_ring[i % CYD_EVENT_RING];
        if (event->seq <= s_journal_seq) {
            continue;
        }
        if (!cyd_event_log_append(event)) {
            // Retry on the next tick; rate-limit the warning so a full/broken journal does not
            // flood the console every 500 ms.
            const uint32_t now = cyd_events_now_ms();
            if (s_journal_warn_ms == 0 || (uint32_t)(now - s_journal_warn_ms) >= 10000u) {
                s_journal_warn_ms = now;
                ESP_LOGW(TAG, "event journal append failed (seq=%lu)", (unsigned long)event->seq);
            }
            break;
        }
        s_journal_warn_ms = 0;
        s_journal_seq = event->seq;
    }
    unlock();
}

uint32_t cyd_events_next_seq(void) {
    lock();
    const uint32_t next = s_next_seq;
    unlock();
    return next;
}

uint32_t cyd_events_dropped(void) {
    lock();
    const uint32_t dropped = cyd_event_log_ready() ? cyd_event_log_dropped() : s_dropped;
    unlock();
    return dropped;
}

// --- JSON writer -------------------------------------------------------------------------------

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool ok;
} jw_t;

static void jw_raw(jw_t *w, const char *text) {
    if (!w->ok) return;
    const size_t n = strlen(text);
    if (w->len + n + 1 > w->cap) { w->ok = false; return; }
    memcpy(w->buf + w->len, text, n);
    w->len += n;
    w->buf[w->len] = '\0';
}

static void jw_string(jw_t *w, const char *text) {
    jw_raw(w, "\"");
    for (const char *p = text; *p != '\0' && w->ok; p++) {
        char escaped[8];
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            escaped[0] = '\\'; escaped[1] = (char)c; escaped[2] = '\0';
        } else if (c < 0x20) {
            snprintf(escaped, sizeof(escaped), "\\u%04x", c);
        } else {
            escaped[0] = (char)c; escaped[1] = '\0';
        }
        jw_raw(w, escaped);
    }
    jw_raw(w, "\"");
}

static void jw_uint(jw_t *w, uint32_t value) {
    char text[16];
    snprintf(text, sizeof(text), "%lu", (unsigned long)value);
    jw_raw(w, text);
}

// Room kept for the reply tail (],"nextSeq":N,"dropped":N[,"more":true]}) so an event object that
// fills the buffer exactly cannot push the closing fields out.
#define EVENTS_TAIL_RESERVE 80

typedef struct {
    jw_t *w;
    uint32_t after;
    uint32_t since;
    uint32_t last_emitted;
    uint32_t last_seq_seen;
    bool first;
    bool more;
} events_emit_t;

static bool event_matches(const cyd_event_t *event, uint32_t after, uint32_t since) {
    if (event->seq <= after) {
        return false;
    }
    // A wall-clock filter only matches events that carry one; an unsynced stamp is never guessed.
    if (since != 0 && (event->at == 0 || event->at < since)) {
        return false;
    }
    return true;
}

// Appends one event object if it fits with the tail reserve; returns false and rolls the writer back
// when it does not, so the reply is always valid JSON and the caller can paginate.
static bool emit_event(events_emit_t *emit, const cyd_event_t *event) {
    jw_t *w = emit->w;
    if (w->len + EVENTS_TAIL_RESERVE >= w->cap) {
        return false;
    }
    const size_t saved_len = w->len;
    const bool saved_ok = w->ok;
    if (!emit->first) jw_raw(w, ",");
    jw_raw(w, "{\"seq\":");
    jw_uint(w, event->seq);
    jw_raw(w, ",\"ts\":");
    jw_uint(w, event->ts_ms);
    if (event->at != 0) {
        jw_raw(w, ",\"at\":");
        jw_uint(w, event->at);
    }
    jw_raw(w, ",\"row\":");
    jw_string(w, event->row_id);
    jw_raw(w, ",\"kind\":");
    jw_string(w, event->kind);
    jw_raw(w, ",\"data\":");
    jw_string(w, event->data);
    jw_raw(w, "}");
    if (!w->ok) {
        w->len = saved_len;
        w->ok = saved_ok;
        w->buf[w->len] = '\0';
        return false;
    }
    emit->first = false;
    emit->last_emitted = event->seq;
    return true;
}

static bool log_visit(const cyd_event_t *event, void *ctx) {
    events_emit_t *emit = (events_emit_t *)ctx;
    if (event->seq > emit->last_seq_seen) {
        emit->last_seq_seen = event->seq;
    }
    if (!event_matches(event, emit->after, emit->since)) {
        return true;
    }
    if (!emit_event(emit, event)) {
        emit->more = true; // stop at the first event that does not fit; the cursor paginates
        return false;
    }
    return true;
}

bool cyd_events_to_json(uint32_t after, uint32_t since, char *out, size_t cap, uint32_t *next_seq) {
    jw_t w = {.buf = out, .cap = cap, .len = 0, .ok = true};
    if (cap > 0) out[0] = '\0';
    events_emit_t emit = {.w = &w, .after = after, .since = since, .first = true};
    lock();
    jw_raw(&w, "{\"events\":[");
    const bool log_ready = cyd_event_log_ready();
    if (log_ready) {
        // The journal is the retained history (newest 64); stream it without caching it in RAM.
        cyd_event_log_visit(log_visit, &emit);
    }
    if (!emit.more) {
        // The RAM ring holds the newest events and any whose journal append failed (seq above the
        // journal's last record). Without a journal it is the whole history.
        const uint32_t count = s_front < CYD_EVENT_RING ? s_front : CYD_EVENT_RING;
        const uint32_t start = s_front - count;
        for (uint32_t i = start; i < s_front; i++) {
            const cyd_event_t *event = &s_ring[i % CYD_EVENT_RING];
            if (log_ready && event->seq <= emit.last_seq_seen) {
                continue;
            }
            if (!event_matches(event, after, since)) {
                continue;
            }
            if (!emit_event(&emit, event)) {
                emit.more = true;
                break;
            }
        }
    }
    if (emit.more && emit.last_emitted <= after) {
        // Not even the first matching event fits: report a buffer error rather than a "more" cursor
        // that cannot advance past afterSeq.
        unlock();
        return false;
    }
    uint32_t next = s_next_seq;
    if (emit.more) {
        // afterSeq is exclusive, so the next page's cursor is the last seq actually returned.
        next = emit.last_emitted;
    }
    jw_raw(&w, "],\"nextSeq\":");
    jw_uint(&w, next);
    jw_raw(&w, ",\"dropped\":");
    jw_uint(&w, log_ready ? cyd_event_log_dropped() : s_dropped);
    if (emit.more) {
        jw_raw(&w, ",\"more\":true");
    }
    jw_raw(&w, "}");
    if (next_seq != NULL) *next_seq = next;
    unlock();
    return w.ok;
}

// --- Alerts ------------------------------------------------------------------------------------

static uint32_t alerts_add_internal(const char *title, const char *body, cyd_tone_t tone,
                                    bool sticky, uint32_t timeout_ms, uint32_t at_epoch) {
    lock();
    int slot = -1;
    for (int i = 0; i < CYD_ALERTS_MAX; i++) {
        if (s_alerts[i].id == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        // Replace the oldest visible, expiring alert rather than refusing: an alert that never shows
        // is worse. A blocked scheduled slot is replaced only when nothing else can be.
        slot = -1;
        for (int i = 0; i < CYD_ALERTS_MAX; i++) {
            if (!s_alerts[i].visible || s_alerts[i].sticky || s_alerts[i].expires_ms == 0) continue;
            if (slot < 0 || s_alerts[i].expires_ms < s_alerts[slot].expires_ms) slot = i;
        }
        if (slot < 0) {
            for (int i = 0; i < CYD_ALERTS_MAX; i++) {
                if (s_alerts[i].visible) continue;
                if (slot < 0 || s_alerts[i].at_epoch < s_alerts[slot].at_epoch) slot = i;
            }
        }
        if (slot < 0) slot = 0;
    }
    cyd_alert_t *alert = &s_alerts[slot];
    memset(alert, 0, sizeof(*alert));
    alert->id = s_alert_next_id++;
    copy_str(alert->title, sizeof(alert->title), title);
    copy_str(alert->body, sizeof(alert->body), body != NULL ? body : "");
    alert->tone = tone;
    alert->sticky = sticky;
    alert->timeout_ms = timeout_ms == 0 ? 6000 : timeout_ms;
    const uint32_t epoch = cyd_clock_epoch();
    if (at_epoch != 0 && epoch != 0 && at_epoch > epoch) {
        alert->visible = false;
        alert->at_epoch = at_epoch;
        alert->expires_ms = 0;
    } else {
        // Due now (or no clock to wait on): show immediately rather than hold an alert that can
        // never fire.
        alert->visible = true;
        alert->at_epoch = 0;
        alert->expires_ms = sticky ? 0 : cyd_events_now_ms() + alert->timeout_ms;
    }
    const uint32_t id = alert->id;
    const bool visible = alert->visible;
    unlock();
    if (visible) notify(false);
    return id;
}

uint32_t cyd_alerts_add(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                        bool sticky, uint32_t timeout_ms) {
    (void)agent;
    return alerts_add_internal(title, body, tone, sticky, timeout_ms, 0);
}

uint32_t cyd_alerts_add_at(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                           bool sticky, uint32_t timeout_ms, uint32_t at_epoch) {
    (void)agent;
    return alerts_add_internal(title, body, tone, sticky, timeout_ms, at_epoch);
}

void cyd_alerts_tick(void) {
    const uint32_t now = cyd_events_now_ms();
    const uint32_t epoch = cyd_clock_epoch();
    bool changed = false;
    lock();
    for (int i = 0; i < CYD_ALERTS_MAX; i++) {
        cyd_alert_t *alert = &s_alerts[i];
        if (alert->id == 0) {
            continue;
        }
        if (!alert->visible) {
            if (epoch != 0 && alert->at_epoch != 0 && epoch >= alert->at_epoch) {
                alert->visible = true;
                alert->at_epoch = 0;
                alert->expires_ms = alert->sticky ? 0 : now + alert->timeout_ms;
                changed = true;
            }
            continue;
        }
        if (!alert->sticky && alert->expires_ms != 0 &&
            (int32_t)(now - alert->expires_ms) >= 0) {
            memset(alert, 0, sizeof(*alert));
            changed = true;
        }
    }
    unlock();
    if (changed) {
        notify(false);
    }
}

bool cyd_alerts_dismiss(uint32_t id, bool from_lvgl) {
    bool found = false;
    lock();
    for (int i = 0; i < CYD_ALERTS_MAX; i++) {
        if (s_alerts[i].id == id) {
            memset(&s_alerts[i], 0, sizeof(s_alerts[i]));
            found = true;
            break;
        }
    }
    unlock();
    if (found) notify(from_lvgl);
    return found;
}

int cyd_alerts_active(cyd_alert_t *out, int max) {
    int count = 0;
    lock();
    for (int i = 0; i < CYD_ALERTS_MAX && count < max; i++) {
        if (s_alerts[i].id != 0 && s_alerts[i].visible) {
            if (out != NULL) out[count] = s_alerts[i];
            count++;
        }
    }
    unlock();
    return count;
}

bool cyd_alerts_to_json(char *out, size_t cap) {
    jw_t w = {.buf = out, .cap = cap, .len = 0, .ok = true};
    if (cap > 0) out[0] = '\0';
    lock();
    jw_raw(&w, "{\"alerts\":[");
    bool first = true;
    for (int i = 0; i < CYD_ALERTS_MAX; i++) {
        if (s_alerts[i].id == 0 || !s_alerts[i].visible) continue;
        if (!first) jw_raw(&w, ",");
        first = false;
        jw_raw(&w, "{\"id\":");
        jw_uint(&w, s_alerts[i].id);
        jw_raw(&w, ",\"title\":");
        jw_string(&w, s_alerts[i].title);
        jw_raw(&w, ",\"body\":");
        jw_string(&w, s_alerts[i].body);
        jw_raw(&w, ",\"tone\":");
        jw_string(&w, cyd_tone_name(s_alerts[i].tone));
        jw_raw(&w, ",\"sticky\":");
        jw_raw(&w, s_alerts[i].sticky ? "true" : "false");
        jw_raw(&w, "}");
    }
    jw_raw(&w, "]}");
    unlock();
    return w.ok;
}

// --- Prompt ------------------------------------------------------------------------------------

bool cyd_prompt_snapshot(cyd_prompt_t *out) {
    lock();
    const bool active = s_prompt.active;
    *out = s_prompt;
    unlock();
    return active;
}

bool cyd_prompt_ask(const char *agent, const char *question, const cyd_prompt_option_t *options,
                    int option_count, bool urgent, cyd_prompt_t *created, char *err, size_t err_cap) {
    if (option_count < 1 || option_count > CYD_PROMPT_OPTIONS) {
        snprintf(err, err_cap, "options must contain 1..%d entries", CYD_PROMPT_OPTIONS);
        return false;
    }
    for (int i = 0; i < option_count; i++) {
        if (options[i].id[0] == '\0' || options[i].label[0] == '\0') {
            snprintf(err, err_cap, "option %d needs id and label", i);
            return false;
        }
    }
    lock();
    if (s_waiting) {
        // A waiter is blocked on the current prompt; replacing it mid-wait would answer that call
        // with the replacement rather than its own question, so this is a conflict.
        snprintf(err, err_cap, "another request is waiting for an answer");
        unlock();
        return false;
    }
    char replaced_question[CYD_PROMPT_QUESTION_LEN] = {0};
    bool did_replace = false;
    if (s_prompt.active && !s_prompt.answered) {
        s_replaced_id = s_prompt.id;
        s_prompt.replaced = true;
        s_prompt.active = false;
        copy_str(replaced_question, sizeof(replaced_question), s_prompt.question);
        did_replace = true;
        xSemaphoreGive(s_answer_sem);
    }
    memset(&s_prompt, 0, sizeof(s_prompt));
    // Drop stale tokens left by a replacement/cancel whose waiter already gave up.
    while (xSemaphoreTake(s_answer_sem, 0) == pdTRUE) {
    }
    s_grace_armed = false; // a new prompt arms its grace only once its first wait ends
    s_prompt.active = true;
    s_prompt.id = s_prompt_next_id++;
    copy_str(s_prompt.agent, sizeof(s_prompt.agent), agent != NULL && agent[0] != '\0' ? agent : "agent");
    copy_str(s_prompt.question, sizeof(s_prompt.question), question);
    s_prompt.option_count = option_count;
    for (int i = 0; i < option_count; i++) {
        s_prompt.options[i] = options[i];
    }
    s_prompt.urgent = urgent;
    s_prompt.created_ms = cyd_events_now_ms();
    *created = s_prompt;
    unlock();
    if (did_replace) {
        cyd_events_add("prompt", "replaced", replaced_question);
    }
    notify(false);
    return true;
}

bool cyd_prompt_wait(uint32_t prompt_id, uint32_t timeout_ms, char *option, size_t option_cap,
                     bool *timed_out, bool *replaced, bool *cancelled) {
    *timed_out = false;
    *replaced = false;
    *cancelled = false;
    if (option_cap > 0) option[0] = '\0';

    lock();
    if (s_prompt.id != prompt_id || !s_prompt.active) {
        unlock();
        return false;
    }
    if (s_waiting) {
        unlock();
        return false;
    }
    s_waiting = true;
    s_grace_armed = false; // a waiter attached: cancel the no-waiter grace
    unlock();

    const TickType_t ticks = timeout_ms == 0 ? 0 : pdMS_TO_TICKS(timeout_ms);
    const bool signalled = xSemaphoreTake(s_answer_sem, ticks) == pdTRUE;

    lock();
    s_waiting = false;
    bool ok = false;
    if (s_replaced_id == prompt_id) {
        s_replaced_id = 0;
        *replaced = true;
    } else if (s_prompt.id != prompt_id) {
        *cancelled = true;
    } else if (s_prompt.replaced) {
        *replaced = true;
    } else if (s_prompt.answered) {
        copy_str(option, option_cap, s_prompt.answer);
        ok = true;
        // Leave the semaphore empty so a second waiter blocks instead of replaying the answer.
    } else if (!signalled) {
        *timed_out = true;
    } else {
        *cancelled = true;
    }
    // If the prompt is still pending (this wait timed out and nobody answered/replaced it), hold it
    // for the no-waiter grace so a wait_for_answer can attach; the housekeeping task dismisses it.
    if (s_prompt.active && !s_prompt.answered && s_prompt.id == prompt_id) {
        s_grace_deadline_ms = cyd_events_now_ms() + PROMPT_NO_WAITER_GRACE_MS;
        s_grace_armed = true;
    } else {
        s_grace_armed = false;
    }
    unlock();
    return ok;
}

bool cyd_prompt_cancel(uint32_t prompt_id, bool from_lvgl) {
    bool found = false;
    lock();
    char question[CYD_PROMPT_QUESTION_LEN] = {0};
    if (s_prompt.id == prompt_id && s_prompt.active) {
        s_prompt.active = false;
        s_prompt.replaced = false;
        s_grace_armed = false;
        copy_str(question, sizeof(question), s_prompt.question);
        xSemaphoreGive(s_answer_sem);
        found = true;
    }
    unlock();
    if (found) {
        cyd_events_add("prompt", "cancelled", question);
        notify(from_lvgl);
    }
    return found;
}

bool cyd_prompt_answer(uint32_t prompt_id, const char *option) {
    bool found = false;
    lock();
    if (s_prompt.id == prompt_id && s_prompt.active && !s_prompt.answered) {
        bool valid = false;
        for (int i = 0; i < s_prompt.option_count; i++) {
            if (strcmp(s_prompt.options[i].id, option) == 0) {
                valid = true;
                break;
            }
        }
        if (valid) {
            s_prompt.answered = true;
            s_prompt.active = false;
            s_grace_armed = false;
            copy_str(s_prompt.answer, sizeof(s_prompt.answer), option);
            xSemaphoreGive(s_answer_sem);
            found = true;
        }
    }
    unlock();
    if (found) {
        cyd_events_add("prompt", "answer", option);
        notify(true);
    }
    return found;
}

// --- Presence ----------------------------------------------------------------------------------

void cyd_presence_set(const char *agent, const char *state, const char *detail) {
    lock();
    copy_str(s_presence_agent, sizeof(s_presence_agent), agent != NULL ? agent : "");
    copy_str(s_presence_state, sizeof(s_presence_state), state != NULL ? state : "");
    copy_str(s_presence_detail, sizeof(s_presence_detail), detail != NULL ? detail : "");
    s_presence_ms = cyd_events_now_ms();
    unlock();
    notify(false);
}

bool cyd_presence_text(char *out, size_t cap) {
    if (cap > 0) out[0] = '\0';
    lock();
    const bool fresh = s_presence_agent[0] != '\0' &&
                       cyd_events_now_ms() - s_presence_ms < PRESENCE_MAX_AGE_MS;
    if (fresh) {
        if (s_presence_detail[0] != '\0') {
            snprintf(out, cap, "%s - %s", s_presence_agent, s_presence_detail);
        } else {
            snprintf(out, cap, "%s - %s", s_presence_agent, s_presence_state);
        }
    }
    unlock();
    return fresh;
}

// --- Housekeeping ------------------------------------------------------------------------------

static void tick_task(void *arg) {
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        // Push the newest events to the durable journal off the LVGL task (I17).
        cyd_events_flush();
        // Alerts first: scheduled ones wake at their wall-clock time, visible ones expire.
        cyd_alerts_tick();
        // A running timer that reached zero completes here (<= 500 ms late): alert + timer_done
        // event, so an agent learns about it on its next events_get without holding a call.
        char done_id[CYD_ID_LEN];
        for (;;) {
            if (!cyd_model_timer_tick(cyd_events_now_ms(), done_id, sizeof(done_id))) {
                break;
            }
            char label[CYD_LABEL_LEN] = "Timer";
            cyd_row_t row;
            if (cyd_model_find_row(done_id, &row) && row.label[0] != '\0') {
                copy_str(label, sizeof(label), row.label);
            }
            cyd_alerts_add("timer", "Timer done", label, CYD_TONE_OK, false, 6000);
            cyd_events_add(done_id, "timer_done", label);
        }
        const uint32_t now = cyd_events_now_ms();
        bool changed = false;
        bool expired = false;
        char expired_question[CYD_PROMPT_QUESTION_LEN] = {0};

        lock();
        if (s_prompt.active && now - s_prompt.created_ms >= PROMPT_MAX_LIFETIME_MS) {
            s_prompt.active = false;
            s_prompt.replaced = true;
            s_grace_armed = false;
            xSemaphoreGive(s_answer_sem);
            changed = true;
        } else if (s_prompt.active && !s_waiting && s_grace_armed &&
                   (int32_t)(now - s_grace_deadline_ms) >= 0) {
            // Nobody attached within the grace after the last wait ended: dismiss the prompt so the
            // modal clears and the underlying screen shows again.
            copy_str(expired_question, sizeof(expired_question), s_prompt.question);
            s_prompt.active = false;
            s_grace_armed = false;
            xSemaphoreGive(s_answer_sem);
            expired = true;
            changed = true;
        }
        if (s_presence_agent[0] != '\0' && now - s_presence_ms >= PRESENCE_MAX_AGE_MS) {
            s_presence_agent[0] = '\0';
            changed = true;
        }
        unlock();

        if (expired) {
            cyd_events_add("prompt", "prompt_expired", expired_question);
        }
        if (changed) {
            notify(false);
        }
    }
}

void cyd_events_start(void) {
    // 4096: the tick copies a cyd_row_t (~720 B) to read a completed timer's label alongside the
    // prompt locals; 3072 was tight.
    xTaskCreate(tick_task, "events_tick", 4096, NULL, 2, NULL);
}
