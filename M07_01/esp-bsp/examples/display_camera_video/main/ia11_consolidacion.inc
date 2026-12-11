/* IA12_FINAL: camera callback owns session; no access authorization. */
static uint32_t ia11_frame_count;
static int64_t ia11_start_us, ia11_capture_start_us;
static bool ia11_validated;
static bool ia13_pending; /* IA13_FIX01 */
static void ia11_reset(void)
{
    int64_t now = esp_timer_get_time();
    if (ia12_face_active && now - ia12_last_face_us < 2000000LL) return;
    if (ia12_captured > ia12_saved + ia12_failed) return;
    if (ia13_busy()) return;
    if (ia13_pending) {
        ia13_pending=false;
        ia13_notify();
        if (ia13_busy()) return;
    }
    ia12_face_active = false;
    ia12_captured = ia12_saved = ia12_failed = 0;
    ia12_person_evidence = ia12_card_evidence = 0;
    ia12_finalized = false;
    ia12_last_capture_us = 0;
    ia11_start_us = ia11_capture_start_us = 0;
    ia11_validated = false;
    ia10_prev_ok = false;
    ia10_evidence_us = 0;
    ia10_person_hits = ia10_photo_hits = 0;
    ia10_result = 0;
    ia11_result = 0;
}
static void ia11_sample(const uint8_t *buf, uint32_t w, uint32_t h, size_t len)
{
    if (!buf || w < 64 || h < 64 || len < (size_t)w*h*2U) return;
    if ((++ia11_frame_count % 4U) != 0U) return;
    face_detection_t f = {0};
    TickType_t tick = 0;
    if (!face_ai_mutex || xSemaphoreTake(face_ai_mutex, 0) != pdTRUE) return;
    f = ia04_face_roi; tick = ia04_roi_tick;
    xSemaphoreGive(face_ai_mutex);
    int64_t now = esp_timer_get_time();
    if (!esp_dl_enabled || !f.detected || !tick ||
        (xTaskGetTickCount()-tick) > pdMS_TO_TICKS(900)) {
        if (ia12_face_active && now-ia12_last_face_us >= 900000LL && !ia12_finalized) {
            ia12_finalized = true; ia11_result = 3;
        }
        ia11_reset(); return;
    }
    int x1=f.x1, y1=f.y1, x2=f.x2, y2=f.y2;
    if (x1<0) x1=0;
    if (y1<0) y1=0;
    if (x2>(int)w) x2=(int)w;
    if (y2>(int)h) y2=(int)h;
    if (x2-x1<48 || y2-y1<48) {
        if (ia12_face_active && now-ia12_last_face_us >= 900000LL && !ia12_finalized) { ia12_finalized=true; ia11_result=3; }
        ia11_reset(); return;
    }
    ia12_face_active=true; ia12_last_face_us=now;
    if (ia13_busy() || ia13_pending || ia12_finalized) return;
    if (!ia11_start_us) {
        ia11_start_us=now; ia10_prev_ok=false; ia10_evidence_us=0;
        ia10_person_hits=ia10_photo_hits=0; ia10_result=0;
    }
    bool fresh=ia10_evidence_us && now-ia10_evidence_us<=1200000LL;
    if (!ia11_validated) {
        int64_t elapsed=now-ia11_start_us;
        if (elapsed<5000000LL) { ia11_result=10+5-(int)(elapsed/1000000LL); return; }
        if (!fresh || ia10_result!=1) {
            ia11_result=(fresh && ia10_result==2)?2:3;
            ia12_finalized=true;
            ESP_LOGI("IA12", "FINAL NO VALIDADO state=%d (SIN ACCESO)", (int)ia11_result);
            return;
        }
        ia11_validated=true; ia11_capture_start_us=now; ia11_result=10;
        ESP_LOGI("IA12", "VALIDADO TEMPORALMENTE (SIN ACCESO)");
        return;
    }
    if (ia12_failed || !ia12_queue || now-ia11_capture_start_us>8000000LL || (fresh && ia10_result==2)) {
        ia11_result=(fresh && ia10_result==2)?2:3; ia12_finalized=true; return;
    }
    if (ia12_captured<5) {
        ia12_capture(buf,w,h,len,x1,y1,x2,y2);
        if (ia12_captured) ia11_result=3+ia12_captured;
        return;
    }
    if (ia12_saved+ia12_failed<5) return;
    ia11_result=(ia12_saved==5 && !ia12_failed)?1:3;
    if (ia11_result==1) { ia13_pending=true; ESP_LOGI("IA13", "FIX01 ESPERA RETIRO 2s"); }
    ia12_finalized=true;
    ESP_LOGI("IA12", "FINAL saved=%u failed=%u (SIN ACCESO)", (unsigned)ia12_saved,(unsigned)ia12_failed);
}
