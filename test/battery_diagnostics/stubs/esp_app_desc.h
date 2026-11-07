#pragma once
struct esp_app_desc_t { const char* version = "v1.3.3-test"; };
inline const esp_app_desc_t* esp_app_get_description() {
  static esp_app_desc_t descriptor;
  return &descriptor;
}
