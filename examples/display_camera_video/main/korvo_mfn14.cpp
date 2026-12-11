#include "human_face_recognition.hpp"
#include "dl_model_base.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
extern const uint8_t packed_model[] asm("_binary_human_face_feat_espdl_start");
static void snapshot(const char *phase) {
    ESP_LOGI("MFN16", "%s internal=%u largest=%u psram=%u", phase,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}
static void probe(void *) {
    vTaskDelay(pdMS_TO_TICKS(60000));
    snapshot("before");
    int64_t start = esp_timer_get_time();
    {
        dl::Model model((const char *)packed_model, "human_face_feat_mfn_s8_v1.espdl", fbs::MODEL_LOCATION_IN_FLASH_RODATA);
        model.minimize();
        snapshot("loaded");
        auto inputs = model.get_inputs();
        auto outputs = model.get_outputs();
        if (inputs.size() == 1 && outputs.size() == 1) {
            auto *in = inputs.begin()->second;
            auto *out = outputs.begin()->second;
            if (in && out && in->data && out->data && in->get_size() == 112*112*3 && in->dtype == dl::DATA_TYPE_INT8) {
                auto *p = static_cast<int8_t *>(in->data);
                uint32_t baseline=0; unsigned matches=0; long long total=0, low=0, high=0;
                for (int i=0;i<20;i++) {
                for (int y=0;y<112;y++) for(int x=0;x<112;x++) for(int c=0;c<3;c++) {
                    float v = ((x*3+y*5+c*37)%256-127.5f)/127.5f;
                    float q = std::round(std::ldexp(v,-in->exponent));
                    p[(y*112+x)*3+c] = (int8_t)(q < -128 ? -128 : q > 127 ? 127 : q);
                }
                start=esp_timer_get_time();
                model.run();
                long long ms=(esp_timer_get_time()-start)/1000;
                // Compare raw INT8 output only; no identity data.
                if (!out->data || out->get_size()!=512 || out->dtype!=dl::DATA_TYPE_INT8) {
                    ESP_LOGE("MFN16", "unexpected output layout dtype=%d", (int)out->dtype);
                    break;
                }
                auto *qout=static_cast<const uint8_t *>(out->data);
                uint32_t hash=2166136261u;
                for(int j=0;j<512;j++) hash=(hash^qout[j])*16777619u;
                if(i==0) { baseline=hash; low=high=ms; }
                if(hash==baseline) matches++;
                if(ms<low) low=ms;
                if(ms>high) high=ms;
                total+=ms;
                ESP_LOGI("MFN16", "RUN %d/20 ms=%lld hash=%08lx match=%d", i+1, ms, (unsigned long)hash, hash==baseline);
                snapshot("after_run");
                vTaskDelay(pdMS_TO_TICKS(250));
                }
                ESP_LOGI("MFN16", "SUMMARY matches=%u/20 total_ms=%lld min_ms=%lld max_ms=%lld", matches,total,low,high);
            } else ESP_LOGE("MFN16", "unexpected tensor layout; no inference");
        } else ESP_LOGE("MFN16", "unexpected input/output count");
    }
    snapshot("released");
    ESP_LOGI("MFN16", "TEST END - synthetic only");
    vTaskDelete(nullptr);
}
extern "C" void korvo_mfn14_start(void) {
    if (xTaskCreate(probe, "mfn16", 8192, nullptr, 1, nullptr) != pdPASS)
        ESP_LOGE("MFN16", "task allocation failed");
}
