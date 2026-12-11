#include <stdint.h>
#include <stddef.h>
#include <inttypes.h>
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
extern const uint8_t mfn11_data[] asm("_binary_mfn11_patterns_bin_start");
void mfn11_run_patterns(void) {
 const size_t n=128*128;
 uint8_t *gray=heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(!gray){ESP_LOGE("MFN11","allocation failed");return;}
 for(unsigned k=0;k<5;k++){
  int64_t t=esp_timer_get_time(); uint64_t sum=0,sq=0,edge=0; unsigned clip=0;
  const uint8_t *p=mfn11_data+k*n*3;
  for(size_t i=0;i<n;i++){unsigned v=(77u*p[3*i]+150u*p[3*i+1]+29u*p[3*i+2]+128u)>>8;gray[i]=v;sum+=v;sq+=v*v;clip+=(v<=5||v>=250);}
  for(size_t i=0;i<n;i++)if(i%128){int d=(int)gray[i]-gray[i-1];edge+=(unsigned)(d<0?-d:d);}
  ESP_LOGI("MFN11","pattern=%u sum=%" PRIu64 " sq=%" PRIu64 " edge=%" PRIu64 " clip=%u us=%lld",k,sum,sq,edge,clip,(long long)(esp_timer_get_time()-t));
 }
 heap_caps_free(gray);
}
