/* Bounded synthetic benchmark; no camera or access data. */
#include <math.h>
static esp_err_t mfn21c_diag(httpd_req_t *r)
{
    enum { N=512, REPS=20 };
    volatile int8_t a[N], b[N];
    for(int i=0;i<N;i++){a[i]=127;b[i]=-128;}
    volatile int32_t dot=0, aa=0, bb=0;
    volatile double na=0, nb=0;
    int64_t t0=esp_timer_get_time();
    for(int k=0;k<REPS;k++) {int32_t d=0; for(int i=0;i<N;i++) d+=(int32_t)a[i]*b[i]; dot=d;}
    int64_t t1=esp_timer_get_time();
    for(int k=0;k<REPS;k++) {int32_t x=0,y=0; for(int i=0;i<N;i++){int32_t u=a[i],v=b[i];x+=u*u;y+=v*v;} aa=x;bb=y;}
    int64_t t2=esp_timer_get_time();
    for(int k=0;k<REPS;k++){na=sqrt((double)aa);nb=sqrt((double)bb);}
    int64_t t3=esp_timer_get_time();
    bool ok=dot==-8323072 && aa==8258048 && bb==8388608 && fabs(na-2873.681958742129)<1e-9 && fabs(nb-2896.309375740099)<1e-9;
    char body[512];
    int n=snprintf(body,sizeof(body),"{\"synthetic_only\":true,\"pass\":%s,\"repetitions\":%d,\"components\":%d,\"dot_us\":%lld,\"squares_us\":%lld,\"sqrt_pair_us\":%lld,\"dot\":%ld,\"aa\":%ld,\"bb\":%ld}",ok?"true":"false",REPS,N,(long long)(t1-t0),(long long)(t2-t1),(long long)(t3-t2),(long)dot,(long)aa,(long)bb);
    if(n<0 || (size_t)n>=sizeof(body)) return ESP_FAIL;
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,body);
}
