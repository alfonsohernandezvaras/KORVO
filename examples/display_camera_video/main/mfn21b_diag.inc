/* Synthetic arithmetic only; independent of MFN21-A. */
#include <math.h>
static esp_err_t mfn21b_diag(httpd_req_t *r)
{
    const int values[5][2]={{127,127},{-128,-128},{-128,127},{0,127},{1,-1}};
    const int32_t expected[5]={8258048,8388608,-8323072,0,-512};
    char body[1024]; size_t used=0; int passed=0;
    int64_t start=esp_timer_get_time();
    int n=snprintf(body,sizeof(body),"{\"synthetic_only\":true,\"results\":[");
    if(n<0 || (size_t)n>=sizeof(body)) return ESP_FAIL;
    used=(size_t)n;
    for(int t=0;t<5;t++) {
        volatile int8_t a=values[t][0], b=values[t][1];
        int32_t dot=0,aa=0,bb=0;
        for(int i=0;i<512;i++){int32_t x=a,y=b;dot+=x*y;aa+=x*x;bb+=y*y;}
        double na=sqrt((double)aa),nb=sqrt((double)bb);
        bool ok=dot==expected[t] && aa==512*values[t][0]*values[t][0] && bb==512*values[t][1]*values[t][1] && fabs(na-fabs((double)a)*sqrt(512.0))<1e-9 && fabs(nb-fabs((double)b)*sqrt(512.0))<1e-9;
        passed+=ok;
        n=snprintf(body+used,sizeof(body)-used,"%s{\"case\":%d,\"dot\":%ld,\"aa\":%ld,\"bb\":%ld,\"normA\":%.12f,\"normB\":%.12f,\"pass\":%s}",t?",":"",t+1,(long)dot,(long)aa,(long)bb,na,nb,ok?"true":"false");
        if(n<0 || (size_t)n>=sizeof(body)-used) return ESP_FAIL;
        used+=(size_t)n;
    }
    n=snprintf(body+used,sizeof(body)-used,"],\"pass\":%s,\"cases\":5,\"elapsed_us\":%lld}",passed==5?"true":"false",(long long)(esp_timer_get_time()-start));
    if(n<0 || (size_t)n>=sizeof(body)-used) return ESP_FAIL;
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,body);
}
