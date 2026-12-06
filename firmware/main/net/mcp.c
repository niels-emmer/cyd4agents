#include "mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "args.h"
#include "board.h"
#include "esp_log.h"
#include "json.h"

static const char *TAG = "mcp";

#define MCP_PROTOCOL "2025-06-18"

static const char TOOLS_JSON[] =
    "{\"tools\":["
    "{\"name\":\"screen_get\",\"description\":\"Read the current screen document.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"screen_set\",\"description\":\"Replace the whole screen (title + up to 8 rows).\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"screen\":{\"type\":\"object\"}},"
    "\"required\":[\"screen\"]}},"
    "{\"name\":\"row_update\",\"description\":\"Patch one row by id in place.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},"
    "\"value\":{\"type\":[\"string\",\"number\"]},\"on\":{\"type\":\"boolean\"},"
    "\"tone\":{\"type\":\"string\"},\"label\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"alert\",\"description\":\"Show a banner on the panel.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"agent\":{\"type\":\"string\"},"
    "\"title\":{\"type\":\"string\"},\"body\":{\"type\":\"string\"},"
    "\"tone\":{\"type\":\"string\"},\"sticky\":{\"type\":\"boolean\"},"
    "\"timeoutMs\":{\"type\":\"integer\"}},\"required\":[\"title\"]}},"
    "{\"name\":\"dismiss\",\"description\":\"Dismiss an alert by id.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"}},"
    "\"required\":[\"id\"]}},"
    "{\"name\":\"ask\",\"description\":\"Ask the human a question and wait for a tap.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"agent\":{\"type\":\"string\"},"
    "\"question\":{\"type\":\"string\"},\"options\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},"
    "\"timeoutMs\":{\"type\":\"integer\"},\"urgent\":{\"type\":\"boolean\"}},"
    "\"required\":[\"question\",\"options\"]}},"
    "{\"name\":\"wait_for_answer\",\"description\":\"Wait again on a pending prompt.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"promptId\":{\"type\":\"integer\"},"
    "\"timeoutMs\":{\"type\":\"integer\"}},\"required\":[\"promptId\"]}},"
    "{\"name\":\"cancel_prompt\",\"description\":\"Cancel a pending prompt.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"promptId\":{\"type\":\"integer\"}},"
    "\"required\":[\"promptId\"]}},"
    "{\"name\":\"events_get\",\"description\":\"Read taps/answers after a sequence number.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"afterSeq\":{\"type\":\"integer\"}}}},"
    "{\"name\":\"presence\",\"description\":\"Show what an agent is doing in the status strip.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"agent\":{\"type\":\"string\"},"
    "\"state\":{\"type\":\"string\"},\"detail\":{\"type\":\"string\"}},"
    "\"required\":[\"agent\",\"state\"]}},"
    "{\"name\":\"ha_states\",\"description\":\"Read Home Assistant state for bound entities.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"entity\":{\"type\":\"string\"},"
    "\"domain\":{\"type\":\"string\"}}}},"
    "{\"name\":\"ha_call\",\"description\":\"Call a Home Assistant service.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"domain\":{\"type\":\"string\"},"
    "\"service\":{\"type\":\"string\"},\"entity_id\":{\"type\":\"string\"},"
    "\"data\":{\"type\":\"object\"}},\"required\":[\"domain\",\"service\"]}},"
    "{\"name\":\"ha_scenes\",\"description\":\"List scenes referenced by the screen.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"device_status\",\"description\":\"Firmware, IP, heap, WiFi and HA health.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"set_brightness\",\"description\":\"Set the backlight 0..100 percent.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"percent\":{\"type\":\"integer\"}},"
    "\"required\":[\"percent\"]}}"
    "]}";

static void append_escaped(char *out, size_t cap, size_t *used, const char *text) {
    for (const char *p = text; *p != '\0' && *used + 2 < cap; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            out[(*used)++] = '\\';
            out[(*used)++] = (char)c;
        } else if (c == '\n') {
            out[(*used)++] = '\\';
            out[(*used)++] = 'n';
        } else if (c < 0x20) {
            // Control characters do not appear in tool output; replace rather than emit invalid JSON.
            out[(*used)++] = ' ';
        } else {
            out[(*used)++] = (char)c;
        }
    }
    out[*used] = '\0';
}

static int error_response(const char *id, int code, const char *message, char *out, size_t cap) {
    snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}",
             id, code, message);
    return 200;
}

int cyd_mcp_handle(const char *body, size_t len, char *out, size_t cap) {
    if (cap > 0) out[0] = '\0';

    cyd_json_t cursor;
    cyd_json_init(&cursor, body, len);
    if (!cyd_json_eat(&cursor, '{')) {
        return error_response("null", -32700, "parse error", out, cap);
    }

    char id[64] = "null";
    char method[40] = "";
    const char *params = NULL;
    size_t params_len = 0;
    bool have_params = false;

    if (!cyd_json_eat(&cursor, '}')) {
        do {
            char name[24];
            if (!cyd_json_member(&cursor, name, sizeof(name))) {
                return error_response(id, -32700, "parse error", out, cap);
            }
            if (strcmp(name, "id") == 0) {
                const char *raw = NULL;
                size_t span = 0;
                if (!cyd_json_raw(&cursor, &raw, &span) || span >= sizeof(id)) {
                    return error_response("null", -32700, "invalid id", out, cap);
                }
                memcpy(id, raw, span);
                id[span] = '\0';
            } else if (strcmp(name, "method") == 0) {
                if (!cyd_json_string(&cursor, method, sizeof(method))) {
                    return error_response(id, -32700, "method must be a string", out, cap);
                }
            } else if (strcmp(name, "params") == 0) {
                have_params = cyd_json_raw(&cursor, &params, &params_len);
                if (!have_params) {
                    return error_response(id, -32700, "invalid params", out, cap);
                }
            } else if (!cyd_json_skip(&cursor)) {
                return error_response(id, -32700, "parse error", out, cap);
            }
        } while (cyd_json_eat(&cursor, ','));
        if (!cyd_json_eat(&cursor, '}')) {
            return error_response(id, -32700, "unterminated request", out, cap);
        }
    }

    if (method[0] == '\0') {
        return error_response(id, -32600, "invalid request: method is required", out, cap);
    }
    const bool notification = strcmp(id, "null") == 0;

    if (strcmp(method, "initialize") == 0) {
        if (notification) return 202;
        snprintf(out, cap,
                 "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"%s\","
                 "\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"cyd4agents\","
                 "\"version\":\"%s\"}}}",
                 id, MCP_PROTOCOL, CYD_FW_VERSION);
        return 200;
    }
    if (strcmp(method, "notifications/initialized") == 0 || strcmp(method, "notifications/cancelled") == 0) {
        return 202;
    }
    if (strcmp(method, "ping") == 0) {
        if (notification) return 202;
        snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{}}", id);
        return 200;
    }
    if (strcmp(method, "tools/list") == 0) {
        if (notification) return 202;
        const int head = snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":", id);
        if (head <= 0 || (size_t)head + strlen(TOOLS_JSON) + 2 > cap) {
            return error_response(id, -32603, "response buffer too small", out, cap);
        }
        memcpy(out + head, TOOLS_JSON, strlen(TOOLS_JSON));
        out[head + strlen(TOOLS_JSON)] = '}';
        out[head + strlen(TOOLS_JSON) + 1] = '\0';
        return 200;
    }
    if (strcmp(method, "tools/call") == 0) {
        if (notification) return 202;
        if (!have_params) {
            return error_response(id, -32602, "params are required", out, cap);
        }
        char name[40];
        if (!args_string(params, params_len, "name", name, sizeof(name))) {
            return error_response(id, -32602, "params.name is required", out, cap);
        }
        const char *arguments = NULL;
        size_t arguments_len = 0;
        if (!args_find(params, params_len, "arguments", &arguments, &arguments_len)) {
            arguments = "{}";
            arguments_len = 2;
        }

        char *result = malloc(4096);
        if (result == NULL) {
            return error_response(id, -32603, "out of memory", out, cap);
        }
        char err[128] = "";
        const cyd_api_result_t code = cyd_api_call(name, arguments, arguments_len, result, 4096, err,
                                                   sizeof(err));
        const int head = snprintf(out, cap,
                                  "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":"
                                  "\"text\",\"text\":\"",
                                  id);
        size_t used = head > 0 ? (size_t)head : 0;
        if (code == CYD_API_OK) {
            append_escaped(out, cap, &used, result);
        } else {
            append_escaped(out, cap, &used, err[0] != '\0' ? err : "tool failed");
        }
        snprintf(out + used, cap - used, "\"}],\"isError\":%s}}", code == CYD_API_OK ? "false" : "true");
        free(result);
        return 200;
    }

    ESP_LOGW(TAG, "unknown method %s", method);
    return error_response(id, -32601, "method not found", out, cap);
}
