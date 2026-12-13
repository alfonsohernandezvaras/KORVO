/* Bounded synthetic resource diagnostic; no camera or access data. */
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>
typedef struct { unsigned free_i, free_p, largest_i, largest_p, min_i, min_p, stack; } mfn21d_snapshot_t;
static mfn21d_snapshot_t mfn21d_snapshot(void)
{
    const uint32_t i=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT, p=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT;
    return (mfn21d_snapshot_t){
        (unsigned)heap_caps_get_free_size(i), (unsigned)heap_caps_get_free_size(p),
        (unsigned)heap_caps_get_largest_free_block(i), (unsigned)heap_caps_get_largest_free_block(p),
        (unsigned)heap_caps_get_minimum_free_size(i), (unsigned)heap_caps_get_minimum_free_size(p),
        (unsigned)uxTaskGetStackHighWaterMark(NULL)};
}
static esp_err_t mfn21d_diag(httpd_req_t *r)
{
    enum { N=512, REPS=20 };
    mfn21d_snapshot_t before=mfn21d_snapshot();
    volatile int8_t a[N], b[N];
    for(int i=0;i<N;i++){a[i]=127;b[i]=-128;}
    volatile int32_t dot=0, aa=0, bb=0;
    volatile double na=0, nb=0;
    int64_t t0=esp_timer_get_time();
    for(int k=0;k<REPS;k++){
        int32_t d=0,x=0,y=0;
        for(int i=0;i<N;i++){int32_t u=a[i],v=b[i];d+=u*v;x+=u*u;y+=v*v;}
        dot=d;aa=x;bb=y;na=sqrt((double)aa);nb=sqrt((double)bb);
    }
    int64_t elapsed=esp_timer_get_time()-t0;
    mfn21d_snapshot_t after=mfn21d_snapshot();
    bool ok=dot==-8323072 && aa==8258048 && bb==8388608 && fabs(na-2873.681958742129)<1e-9 && fabs(nb-2896.309375740099)<1e-9;
    char body[768];
    int n=snprintf(body,sizeof(body),
      "{\"synthetic_only\":true,\"pass\":%s,\"repetitions\":%d,\"elapsed_us\":%lld,"
      "\"before\":{\"internal_free\":%u,\"psram_free\":%u,\"internal_largest\":%u,\"psram_largest\":%u,\"internal_min\":%u,\"psram_min\":%u,\"stack_hwm_bytes\":%u},"
      "\"after\":{\"internal_free\":%u,\"psram_free\":%u,\"internal_largest\":%u,\"psram_largest\":%u,\"internal_min\":%u,\"psram_min\":%u,\"stack_hwm_bytes\":%u},"
      "\"cpu_load\":null}",ok?"true":"false",REPS,(long long)elapsed,
      before.free_i,before.free_p,before.largest_i,before.largest_p,before.min_i,before.min_p,before.stack,
      after.free_i,after.free_p,after.largest_i,after.largest_p,after.min_i,after.min_p,after.stack);
    if(n<0 || (size_t)n>=sizeof(body)) return ESP_FAIL;
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,body);
}
