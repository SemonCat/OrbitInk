#pragma once
enum esp_sleep_source_t { ESP_SLEEP_WAKEUP_UNDEFINED, ESP_SLEEP_WAKEUP_EXT1, ESP_SLEEP_WAKEUP_TIMER };
inline esp_sleep_source_t hostWakeCause = ESP_SLEEP_WAKEUP_UNDEFINED;
inline esp_sleep_source_t esp_sleep_get_wakeup_cause() { return hostWakeCause; }
