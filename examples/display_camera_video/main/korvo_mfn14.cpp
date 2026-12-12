#include "human_face_recognition.hpp"
#include "dl_model_base.hpp"
#include "fbs_model.hpp"
#include <vector>
#include <string>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
extern const uint8_t packed_model[] asm("_binary_human_face_feat_espdl_start");
extern const uint8_t packed_model_end[] asm("_binary_human_face_feat_espdl_end");
static const std::vector<std::string> *trace_names = nullptr;
static TaskHandle_t trace_owner = nullptr;
static void *trace_model = nullptr;
static unsigned trace_count = 0;
static void trace_tensor(const char *name, int index, dl::TensorBase *t) {
    if (!t || !t->data || t->dtype != dl::DATA_TYPE_INT8 || t->get_size() <= 0) {
        ESP_LOGW("MFNTRACE", "SKIP index=%d node=%s",index,name?name:"?"); return;
    }
    const auto *v=static_cast<const int8_t *>(t->data);
    uint32_t hash=2166136261u; int lo=127,hi=-128;
    for(int i=0;i<t->get_size();i++) { int a=v[i]; if(a<lo)lo=a; if(a>hi)hi=a; hash=(hash^(uint8_t)a)*16777619u; }
    const auto &s=t->get_shape();
    ESP_LOGI("MFNTRACE", "index=%d node=%s rank=%u shape=%d,%d,%d,%d size=%d exp=%d min=%d max=%d hash=%08lx",index,name?name:"?",(unsigned)s.size(),s.size()>0?s[0]:0,s.size()>1?s[1]:0,s.size()>2?s[2]:0,s.size()>3?s[3]:0,t->get_size(),t->get_exponent(),lo,hi,(unsigned long)hash);
}
extern "C" void korvo_mfn_trace(void *model, int index, const char *name, dl::TensorBase *t) {
    if (xTaskGetCurrentTaskHandle()!=trace_owner || model!=trace_model) return;
    if (trace_names && index >= 0 && static_cast<size_t>(index) < trace_names->size())
        name = (*trace_names)[index].c_str();
    trace_tensor(name,index,t); ++trace_count;
}

static void snapshot(const char *phase) {
    ESP_LOGI("MFN16", "%s internal=%u largest=%u psram=%u", phase,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

// MFN18: ownership of RGB888 transfers only on successful queue send.
struct Mfn18Job { uint8_t *rgb; unsigned index; };
static QueueHandle_t mfn18_queue = nullptr;
extern "C" bool korvo_mfn18_submit(uint8_t *rgb, unsigned index) {
    if (!mfn18_queue || !rgb || index<1 || index>5) return false;
    Mfn18Job j{rgb,index};
    return xQueueSend(mfn18_queue,&j,0)==pdTRUE;
}
static void mfn18_real() {
    Mfn18Job batch[5]{}; unsigned count=0;
    for (;;) {
        Mfn18Job j{};
        if (xQueueReceive(mfn18_queue,&j,count?pdMS_TO_TICKS(15000):portMAX_DELAY)!=pdTRUE) {
            for(unsigned k=0;k<count;k++) heap_caps_free(batch[k].rgb);
            count=0; ESP_LOGW("MFN18","incomplete batch discarded"); continue;
        }
        if (j.index!=count+1) {
            for(unsigned k=0;k<count;k++) heap_caps_free(batch[k].rgb);
            count=0;
            if(j.index!=1) { heap_caps_free(j.rgb); continue; }
        }
        batch[count++]=j;
        if(count!=5) continue;
        snapshot("MFN18 before"); unsigned ok=0; long long total=0;
        {
            dl::Model model((const char *)packed_model, "human_face_feat_mfn_s8_v1.espdl", fbs::MODEL_LOCATION_IN_FLASH_RODATA);
            model.minimize();
            auto inputs=model.get_inputs(); auto outputs=model.get_outputs();
            if(inputs.size()==1 && outputs.size()==1) {
                auto *in=inputs.begin()->second; auto *out=outputs.begin()->second;
                if(in && out && in->data && out->data && in->get_size()==112*112*3 && in->dtype==dl::DATA_TYPE_INT8 && out->get_size()==512 && out->dtype==dl::DATA_TYPE_INT8) {
                    for(unsigned k=0;k<5;k++) {
                        auto *p=static_cast<int8_t *>(in->data);
                        for(unsigned i=0;i<112u*112u*3u;i++) {
                            float v=(batch[k].rgb[i]-127.5f)/127.5f;
                            float q=std::round(std::ldexp(v,-in->exponent));
                            p[i]=(int8_t)(q < -128 ? -128 : q > 127 ? 127 : q);
                        }
                        int64_t t=esp_timer_get_time(); model.run();
                        long long ms=(esp_timer_get_time()-t)/1000;
                        if(!out->data) break;
                        auto *v=static_cast<const int8_t *>(out->data);
                        uint32_t hash=2166136261u; int lo=127,hi=-128; unsigned nz=0;
                        for(unsigned i=0;i<512;i++) { int a=v[i]; if(a<lo)lo=a; if(a>hi)hi=a; nz+=(a!=0); hash=(hash^(uint8_t)a)*16777619u; }
                        ESP_LOGI("MFN18","REAL %u/5 ms=%lld dims=512 hash=%08lx min=%d max=%d nonzero=%u DIAGNOSTIC_ONLY",k+1,ms,(unsigned long)hash,lo,hi,nz);
                        ok++; total+=ms; vTaskDelay(pdMS_TO_TICKS(250));
                    }
                } else ESP_LOGE("MFN18","unexpected tensor layout");
            } else ESP_LOGE("MFN18","unexpected tensor count");
        }
        for(unsigned k=0;k<5;k++) heap_caps_free(batch[k].rgb);
        count=0; snapshot("MFN18 released");
        ESP_LOGI("MFN18","SUMMARY real=%u/5 total_ms=%lld SIN ACCESO",ok,total);
    }
}

static void probe(void *) {
    vTaskDelay(pdMS_TO_TICKS(60000));
    snapshot("before");
    int64_t start = esp_timer_get_time();
    {
        dl::Model model((const char *)packed_model, "human_face_feat_mfn_s8_v1.espdl", fbs::MODEL_LOCATION_IN_FLASH_RODATA);
        // TRACE01_FIX01: recover the same topological order used by Model::build.
        std::vector<std::string> names;
        if (auto *fbs = model.get_fbs_model()) {
            fbs->load_map();
            names = fbs->topological_sort();
            fbs->clear_map();
        }
        model.minimize();
        const size_t packed_size = reinterpret_cast<uintptr_t>(packed_model_end) - reinterpret_cast<uintptr_t>(packed_model);
        uint32_t packed_hash = 2166136261u;
        for (size_t k=0; k<packed_size; ++k) packed_hash=(packed_hash^packed_model[k])*16777619u;
        ESP_LOGI("MFNTRACE", "FIX01 target=esp32s31 model_dir=p4 packed_bytes=%u packed_fnv1a=%08lx names=%u", (unsigned)packed_size, (unsigned long)packed_hash, (unsigned)names.size());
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
                if(i==0) {
                    trace_tensor("INPUT", -1, in);
                    trace_owner = xTaskGetCurrentTaskHandle();
                    trace_model = &model;
                    trace_count = 0;
                    trace_names = &names;
                }
                start=esp_timer_get_time();
                model.run();
                if(i==0) {
                    trace_model = nullptr;
                    trace_owner = nullptr;
                    trace_names = nullptr;
                    std::vector<std::string>().swap(names);
                    trace_tensor("OUTPUT", -1, out);
                    ESP_LOGI("MFNTRACE", "END tensors=%u synthetic_only=1", trace_count);
                    if(out->data && out->dtype==dl::DATA_TYPE_INT8 && out->get_size()==512) {
                        const auto *v=static_cast<const uint8_t *>(out->data);
                        for(int k=0;k<512;k+=32) {
                            char hex[65]; const char *digits="0123456789abcdef";
                            for(int j=0;j<32;j++) { hex[2*j]=digits[v[k+j]>>4]; hex[2*j+1]=digits[v[k+j]&15]; }
                            hex[64]=0; ESP_LOGI("MFNTRACE", "VECTOR offset=%d hex=%s", k, hex);
                        }
                    }
                }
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
    mfn18_real();
    vTaskDelete(nullptr);
}
extern "C" void korvo_mfn14_start(void) {
    if (mfn18_queue) return;
    mfn18_queue=xQueueCreate(5,sizeof(Mfn18Job));
    if (!mfn18_queue) { ESP_LOGE("MFN18","queue allocation failed"); return; }
    if (xTaskCreate(probe, "mfn16", 8192, nullptr, 1, nullptr) != pdPASS) {
        vQueueDelete(mfn18_queue); mfn18_queue=nullptr;
        ESP_LOGE("MFN16", "task allocation failed");
    }
}
