#include "human_face_recognition.hpp"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static void snapshot(const char *phase) {
    ESP_LOGI("MFN14", "%s internal=%u largest=%u psram=%u", phase,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}
static void probe(void *) {
    vTaskDelay(pdMS_TO_TICKS(60000));
    snapshot("before");
    int64_t start = esp_timer_get_time();
    { HumanFaceFeat model(HumanFaceFeat::MFN_S8_V1, false);
      ESP_LOGI("MFN14", "constructor returned ms=%lld", (long long)((esp_timer_get_time()-start)/1000));
      snapshot("loaded"); }
    snapshot("released");
    ESP_LOGI("MFN14", "LOAD TEST END - no inference");
    vTaskDelete(nullptr);
}
extern "C" void korvo_mfn14_start(void) {
    if (xTaskCreate(probe, "mfn14", 8192, nullptr, 1, nullptr) != pdPASS)
        ESP_LOGE("MFN14", "task allocation failed");
}
