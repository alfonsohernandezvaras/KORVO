/* Synthetic arithmetic and heap diagnostics only. */
static esp_err_t mfn19_diag(httpd_req_t *r)
{
    int64_t start=esp_timer_get_time();
    int32_t sum=0, squares=0;
    for(int i=0;i<512;i++){ int32_t v=(i%256)-128; sum+=v; squares+=v*v; }
    bool ok=sum==-256 && squares==2796288;
    char body[512];
    snprintf(body,sizeof(body),"{\"synthetic_only\":true,\"pass\":%s,\"components\":512,\"sum\":%ld,\"squares\":%ld,\"elapsed_us\":%lld,\"internal_free\":%u,\"psram_free\":%u}",ok?"true":"false",(long)sum,(long)squares,(long long)(esp_timer_get_time()-start),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    ESP_LOGI("MFN19D","synthetic selftest %s",ok?"PASS":"FAIL");
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,body);
}
