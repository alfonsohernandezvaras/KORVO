/* MFN17/MFN18: diagnostic only; no identity comparison or access. */
extern bool korvo_mfn18_submit(uint8_t *rgb, unsigned index);
static void mfn17_rgb(const uint8_t *src, unsigned side, unsigned x, unsigned y, uint8_t rgb[3])
{
    size_t i = ((size_t)(side-1-y)*side+(side-1-x))*2;
    uint16_t p = ((uint16_t)src[i]<<8) | src[i+1];
    rgb[0] = (uint8_t)(((p>>11)&31)*255/31);
    rgb[1] = (uint8_t)(((p>>5)&63)*255/63);
    rgb[2] = (uint8_t)((p&31)*255/31);
}
static bool mfn17_selftest(void)
{
    static const uint8_t src[] = {0xf8,0, 0x07,0xe0, 0,0x1f, 0xff,0xff};
    static const uint8_t expected[][3] = {{255,255,255},{0,0,255},{0,255,0},{255,0,0}};
    uint8_t rgb[3];
    for(unsigned y=0;y<2;y++) for(unsigned x=0;x<2;x++) {
        mfn17_rgb(src,2,x,y,rgb);
        for(unsigned c=0;c<3;c++) if(rgb[c]!=expected[y*2+x][c]) return false;
    }
    return true;
}
static void mfn17_inspect(const uint8_t *src, unsigned index)
{
    if (!mfn17_selftest()) { ESP_LOGE("MFN17", "SELFTEST FAIL"); return; }
    uint8_t *rgb = heap_caps_malloc(112u*112u*3u, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rgb) { ESP_LOGW("MFN17", "PSRAM allocation failed"); return; }
    int64_t start = esp_timer_get_time();
    unsigned sum[3]={0,0,0};
    for(unsigned y=0;y<112;y++) for(unsigned x=0;x<112;x++) {
        uint8_t *p=rgb+(y*112+x)*3;
        mfn17_rgb(src,128,(2*x+1)*128/224,(2*y+1)*128/224,p);
        for(unsigned c=0;c<3;c++) sum[c]+=p[c];
    }
    ESP_LOGI("MFN17", "CAPTURE %u SELFTEST OK RGB565BE ROT180 RGB888 112x112x3 bytes=37632 mean_rgb=%u,%u,%u us=%lld DIAGNOSTIC_ONLY",index,sum[0]/12544,sum[1]/12544,sum[2]/12544,(long long)(esp_timer_get_time()-start));
    if (!korvo_mfn18_submit(rgb,index)) {
        ESP_LOGW("MFN18","capture %u not queued",index);
        heap_caps_free(rgb);
    }
}
