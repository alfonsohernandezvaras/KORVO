/* MFN09 timing */
#include <stdint.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static const char *TAG="MFN08";
static void snapshot(const char *phase){
 ESP_LOGI(TAG,"%s uptime_us=%lld internal=%u largest=%u psram=%u largest=%u",phase,(long long)esp_timer_get_time(),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
}
static void probe(void *arg){
 (void)arg; snapshot("before");
 volatile uint32_t *p=heap_caps_malloc(256*1024,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(p){snapshot("allocated"); int64_t total=0, peak=0; uint32_t acc=1;
 for(unsigned pass=0;pass<20;pass++){
 int64_t t=esp_timer_get_time();
 for(unsigned i=0;i<65536;i++){acc=acc*1664525u+1013904223u;p[i]=acc;}
 for(unsigned i=0;i<65536;i++)acc^=p[i];
 int64_t elapsed=esp_timer_get_time()-t; total+=elapsed; if(elapsed>peak)peak=elapsed; ESP_LOGI(TAG,"MFN09 cycle=%u uptime_us=%lld elapsed_us=%lld",pass+1,(long long)esp_timer_get_time(),(long long)elapsed); vTaskDelay(pdMS_TO_TICKS(100));
 }
 ESP_LOGI(TAG,"synthetic active_us=%lld peak_us=%lld mean_us=%lld checksum=%lu stack_watermark=%u",(long long)total,(long long)peak,(long long)(total/20),(unsigned long)acc,(unsigned)uxTaskGetStackHighWaterMark(NULL));
 free((void*)p); }else ESP_LOGW(TAG,"allocation failed");
 snapshot("released_buffer"); vTaskDelete(NULL);
}
// Explicit invocation only; no automatic startup or access integration.
BaseType_t mfn08_start_probe(void){return xTaskCreatePinnedToCore(probe,"mfn08_probe",4096,NULL,1,NULL,1);}
