/* Bounded synthetic arithmetic stability diagnostic. */
static esp_err_t mfn21e_diag(httpd_req_t *r)
{
    enum { N=512, REPS=1000, BATCH=50 };
    volatile int8_t a[N],b[N];
    for(int i=0;i<N;i++){a[i]=127;b[i]=-128;}
    mfn21d_snapshot_t before=mfn21d_snapshot(), low=before;
    unsigned passed=0;
    int64_t total=0, lo=INT64_MAX, hi=0, start=esp_timer_get_time();
    for(int k=0;k<REPS;k++){
        int64_t t=esp_timer_get_time();
        int32_t d=0,x=0,y=0;
        for(int i=0;i<N;i++){int32_t u=a[i],v=b[i];d+=u*v;x+=u*u;y+=v*v;}
        volatile double na=sqrt((double)x),nb=sqrt((double)y);
        if(d==-8323072 && x==8258048 && y==8388608 && fabs(na-2873.681958742129)<1e-9 && fabs(nb-2896.309375740099)<1e-9) passed++;
        int64_t dt=esp_timer_get_time()-t;
        total+=dt;if(dt<lo)lo=dt;if(dt>hi)hi=dt;
        if((k+1)%BATCH==0){
            vTaskDelay(1);
            mfn21d_snapshot_t s=mfn21d_snapshot();
            if(s.free_i<low.free_i)low.free_i=s.free_i;
            if(s.free_p<low.free_p)low.free_p=s.free_p;
            if(s.largest_i<low.largest_i)low.largest_i=s.largest_i;
            if(s.largest_p<low.largest_p)low.largest_p=s.largest_p;
            if(s.stack<low.stack)low.stack=s.stack;
        }
    }
    int64_t wall=esp_timer_get_time()-start;
    mfn21d_snapshot_t after=mfn21d_snapshot();
    char body[1200];
    int n=snprintf(body,sizeof(body),
      "{\"synthetic_only\":true,\"pass\":%s,\"repetitions\":%d,\"passed\":%u,\"failed\":%u,\"batch\":%d,"
      "\"min_us\":%lld,\"max_us\":%lld,\"mean_us\":%.3f,\"wall_us\":%lld,"
      "\"before\":[%u,%u,%u,%u,%u,%u,%u],\"sampled_low\":[%u,%u,%u,%u,%u],\"after\":[%u,%u,%u,%u,%u,%u,%u],"
      "\"snapshot_fields\":[\"internal_free\",\"psram_free\",\"internal_largest\",\"psram_largest\",\"internal_min\",\"psram_min\",\"stack_hwm_bytes\"],"
      "\"sampled_low_fields\":[\"internal_free\",\"psram_free\",\"internal_largest\",\"psram_largest\",\"stack_hwm_bytes\"],\"cpu_load\":null}",
      passed==REPS?"true":"false",REPS,passed,(unsigned)REPS-passed,BATCH,(long long)lo,(long long)hi,(double)total/REPS,(long long)wall,
      before.free_i,before.free_p,before.largest_i,before.largest_p,before.min_i,before.min_p,before.stack,
      low.free_i,low.free_p,low.largest_i,low.largest_p,low.stack,
      after.free_i,after.free_p,after.largest_i,after.largest_p,after.min_i,after.min_p,after.stack);
    if(n<0 || (size_t)n>=sizeof(body))return ESP_FAIL;
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,body);
}
