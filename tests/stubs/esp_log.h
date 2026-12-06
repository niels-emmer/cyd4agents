// Host-test stand-in: log macros evaluate to nothing so the pure modules compile without IDF.
#pragma once

#define ESP_LOGE(tag, fmt, ...) ((void)(tag), (void)0)
#define ESP_LOGW(tag, fmt, ...) ((void)(tag), (void)0)
#define ESP_LOGI(tag, fmt, ...) ((void)(tag), (void)0)
#define ESP_LOGD(tag, fmt, ...) ((void)(tag), (void)0)
#define ESP_LOGV(tag, fmt, ...) ((void)(tag), (void)0)
