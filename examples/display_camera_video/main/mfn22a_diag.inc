#include "mfn22a_math.h"
static esp_err_t mfn22a_diag(httpd_req_t *r) {
    volatile int8_t a[512], b[512];
    const int8_t av[]={127,-128,-128,0,1};
    const int8_t bv[]={127,-128,127,127,-1};
    const int64_t expected[][3]={{8258048,8258048,8258048},{8388608,8388608,8388608},{-8323072,8388608,8258048},{0,0,8258048},{-512,512,512}};
    unsigned passed=0;
    int64_t start=esp_timer_get_time();
    for(unsigned k=0;k<5;k++) {
        for(unsigned i=0;i<512;i++){a[i]=av[k];b[i]=bv[k];}
        mfn22a_result_t v=mfn22a_accumulate(a,b,512);
        if(v.dot==expected[k][0] && v.aa==expected[k][1] && v.bb==expected[k][2]) passed++;
    }
    char body[256];
    int n=snprintf(body,sizeof(body),"{\"synthetic_only\":true,\"pass\":%s,\"cases\":5,\"passed\":%u,\"elapsed_us\":%lld}",passed==5?"true":"false",passed,(long long)(esp_timer_get_time()-start));
    if(n<0 || (size_t)n>=sizeof(body)) return ESP_FAIL;
    httpd_resp_set_type(r,"application/json");
    return httpd_resp_sendstr(r,body);
}
