#include "esp_heap_caps.h"
#include "korvo_hmi.h"
#include "korvo_ia13.h"
#include "korvo_gateway.h"
#include "korvo_video01.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "korvo_bluetooth.h"
#include "korvo_network.h"
#include "korvo_sip.h" /* KORVO_V21_38_SIP_TOP_STATUS */
#include "freertos/task.h"
#include "esp_timer.h"
#include <inttypes.h>
#include "iot_button.h"
#include "freertos/portmacro.h"


static const char *TAG = "korvo_hmi";
/* V21.23 HMI HEALTH ARCH */

static lv_obj_t *s_guide = NULL;
static lv_obj_t *s_message = NULL;
static lv_obj_t *s_face_box = NULL;
static lv_obj_t *s_face_center = NULL;
static lv_obj_t *s_motion_diag = NULL;
static lv_obj_t *s_storage_diag = NULL;
/* KORVO_V17_7_SD_STATUS_CARD_REAL */
static lv_obj_t *s_storage_card = NULL;
static lv_obj_t *s_storage_card_label = NULL;
static lv_obj_t *s_v21_23_sd_keys=NULL;
static lv_obj_t *s_v21_23_sd_vals=NULL;
static lv_obj_t *s_gateway_footer = NULL;
static lv_obj_t *s_video_resolution = NULL;
/* KORVO_PERF01: estadisticas HMI; frame_us proviene de la tarea de camara. */
static lv_obj_t *s_perf_bar = NULL;
static volatile uint32_t s_perf_frames = 0;
static volatile uint32_t s_perf_interval_us = 0;
static volatile int64_t s_perf_last_frame_us = 0;

void korvo_hmi_perf_frame_mark(int64_t frame_us)
{
    int64_t prev = s_perf_last_frame_us;
    if (prev > 0 && frame_us > prev) {
        int64_t d = frame_us - prev;
        if (d < 1000000) s_perf_interval_us = (uint32_t)d;
    }
    s_perf_last_frame_us = frame_us;
    s_perf_frames++;
}

/* MFN13_SNAPSHOT: publish existing HMI sample atomically. */
static uint32_t mfn13_sample;
uint32_t mfn13_perf_snapshot(void) { return __atomic_load_n(&mfn13_sample,__ATOMIC_ACQUIRE); }
static void korvo_perf_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_perf_bar) return;
    static uint32_t prev_frames = 0;
    static int64_t prev_us = 0;
    static uint32_t prev_idle[2] = {0, 0};
    static bool sampled = false;
    int64_t now = esp_timer_get_time();
    uint32_t frames = s_perf_frames;
    uint32_t dt = (prev_us && now > prev_us) ? (uint32_t)(now - prev_us) : 0;
    unsigned fps = dt ? (unsigned)(((uint64_t)(frames - prev_frames) * 1000000ULL + dt/2) / dt) : 0;
    prev_frames = frames;
    prev_us = now;
    unsigned load[2] = {0, 0};
    bool valid[2] = {false, false};
#if configGENERATE_RUN_TIME_STATS
    for (int core = 0; core < 2; ++core) {
        /* PERF01-R3: read each idle task's accumulated run time separately. */
        TaskHandle_t idle = xTaskGetIdleTaskHandleForCore(core);
        if (!idle) continue;
        TaskStatus_t idle_info = {0};
        vTaskGetInfo(idle, &idle_info, pdFALSE, eInvalid);
        uint32_t ticks = (uint32_t)idle_info.ulRunTimeCounter;
        if (sampled && dt) {
            uint32_t delta = ticks - prev_idle[core];
            /* ESP_TIMER proporciona microsegundos; idle <= tiempo real. */
            uint32_t idle_pct = (uint32_t)((uint64_t)delta * 100ULL / dt);
            if (idle_pct > 100) idle_pct = 100;
            load[core] = 100 - idle_pct;
            valid[core] = true;
        }
        prev_idle[core] = ticks;
    }
#endif
    sampled = true;
    char buf[120];
    unsigned interval_ms = (unsigned)((s_perf_interval_us + 500U) / 1000U);
    if (valid[0] && valid[1]) {
        snprintf(buf, sizeof(buf), "FPS:%u | CPU0:%u%% | CPU1:%u%% | HMI:%ums",
                 fps, load[0], load[1], interval_ms);
    } else {
        snprintf(buf, sizeof(buf), "FPS:%u | CPU0:-- | CPU1:-- | HMI:%ums", fps, interval_ms);
    }
    uint32_t packed = (fps > 254 ? 254 : fps) | ((valid[0] ? load[0] : 255U)<<8) | ((valid[1] ? load[1] : 255U)<<16) | (dt ? 0x80000000U : 0U);
    __atomic_store_n(&mfn13_sample,packed,__ATOMIC_RELEASE);
    lv_label_set_text(s_perf_bar, buf);
}

/* KORVO_V19_TOP_VSYNC */
extern uint32_t bsp_display_get_vsync_count(void);
extern uint32_t bsp_display_get_dma_count(void);
extern uint32_t bsp_display_get_health_state(void);
extern uint32_t bsp_display_get_fault_count(void);
extern esp_err_t bsp_display_manual_resync(void);

/* KORVO_V17_8_VISUAL_HMI */
static lv_obj_t *s_v17_sip = NULL;

static lv_obj_t *s_v17_gateway_btn = NULL;
static lv_obj_t *s_v17_reader_btn = NULL;
static lv_obj_t *s_v17_door_btn = NULL;
static lv_obj_t *s_v17_sd_btn = NULL;
static lv_obj_t *s_v17_bt_btn = NULL;
static lv_obj_t *s_v17_location=NULL,*s_v17_gateway=NULL,*s_v17_reader=NULL,*s_v17_door=NULL,*s_v17_sd=NULL,*s_v17_bt=NULL;
static uint32_t s_v17_reader_until=0,s_v17_door_until=0;

/* KORVO_V21_26_STATE_ENGINE
 * Color fijo = salud/estado.
 * Verde parpadeante se reserva para actividad real.
 * NO crea objetos LVGL ni cambia coordenadas.
 */
static volatile bool s_v21_26_web_ok = false;

#define K26_GRAY    0x202830u
#define K26_ORANGE  0xB06000u
#define K26_BLUE    0x005EA8u
#define K26_GREEN   0x008A3Bu
#define K26_RED     0xA02020u

static uint32_t v63_gateway_flag_color(bool configured, bool visible,
                                      bool map_ok, bool control_ok, bool gateway_ready);




/* Dedicated local Bluetooth UI. It is a full-screen mode, hidden when not in use,
 * so the camera view is restored cleanly with no persistent overlay. */
static lv_obj_t *s_bt_panel = NULL;
static lv_obj_t *s_bt_status_label = NULL;
static lv_obj_t *s_bt_error_label = NULL;
static lv_obj_t *s_bt_power_btn = NULL;
static lv_obj_t *s_bt_power_btn_label = NULL;
static lv_obj_t *s_bt_scan_btn = NULL;
static lv_obj_t *s_bt_scan_btn_label = NULL;
static lv_obj_t *s_bt_link_btn = NULL;
static lv_obj_t *s_bt_link_btn_label = NULL;
static lv_obj_t *s_bt_list = NULL;
static lv_obj_t *s_bt_list_hint = NULL;
static lv_obj_t *s_bt_device_row[KORVO_BT_SCAN_MAX] = {0};
static lv_obj_t *s_bt_device_label[KORVO_BT_SCAN_MAX] = {0};
static lv_obj_t *s_bt_device_btn[KORVO_BT_SCAN_MAX] = {0};
static lv_obj_t *s_bt_device_btn_label[KORVO_BT_SCAN_MAX] = {0};
static char s_bt_device_mac[KORVO_BT_SCAN_MAX][KORVO_BT_MAC_MAX] = {{0}};
static volatile bool s_bt_panel_visible = false;
static bool s_awake = false;
static korvo_hmi_face_state_t s_face_state = KORVO_HMI_FACE_NONE;

/* Tall portrait guide agreed for the KORVO access terminal. */
#define GUIDE_W_PERCENT  46
#define GUIDE_H_PERCENT  78

/*
 * Face quality matrix.
 *
 * A single ESP-DL detection is NEVER enough for READY.
 * We validate geometry, size, aspect and temporal stability.
 */
#define FACE_MIN_W_PERCENT          28
#define FACE_MIN_H_PERCENT          34
#define FACE_CENTER_X_MIN_PERCENT   27
#define FACE_CENTER_X_MAX_PERCENT   73
#define FACE_CENTER_Y_MIN_PERCENT   18
#define FACE_CENTER_Y_MAX_PERCENT   82

/* Reject extremely thin/wide detector boxes as unusable face candidates. */
#define FACE_ASPECT_MIN_PERCENT     55
#define FACE_ASPECT_MAX_PERCENT     125

/*
 * Temporal stability thresholds between consecutive detector samples.
 * Percentages are relative to camera dimensions / previous face size.
 */
#define STABLE_CENTER_DELTA_X_PERCENT   4
#define STABLE_CENTER_DELTA_Y_PERCENT   4
#define STABLE_SIZE_DELTA_PERCENT       10

/* Require this many consecutive good/stable samples before READY. */
#define READY_STABLE_SAMPLES            5

typedef struct {
    bool valid;
    int cx;
    int cy;
    int w;
    int h;
    uint32_t stable_samples;
} face_track_t;

static face_track_t s_track = {0};


/* V21.9 CLEAN INPUT: appliance HMI must never be draggable/scrollable. */
static void korvo_lock_object_tree_no_scroll(lv_obj_t *obj)
{
    if (!obj) return;
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
#ifdef LV_OBJ_FLAG_SCROLL_CHAIN_HOR
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
#endif
#ifdef LV_OBJ_FLAG_SCROLL_CHAIN_VER
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
#endif
#ifdef LV_OBJ_FLAG_GESTURE_BUBBLE
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_GESTURE_BUBBLE);
#endif
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; ++i) korvo_lock_object_tree_no_scroll(lv_obj_get_child(obj, i));
}
static void korvo_lock_hmi_no_scroll(void)
{
    lv_obj_t *scr = lv_screen_active();
    if (!scr) return;
    korvo_lock_object_tree_no_scroll(scr);
    lv_obj_scroll_to(scr, 0, 0, LV_ANIM_OFF);
    ESP_LOGW(TAG, "V21.9 HMI LOCK: scroll/drag movement disabled");
}

static lv_obj_t *make_touch_button(lv_obj_t *parent, const char *text,
                                   int width, int height, lv_obj_t **label_out)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, width, height);
    lv_obj_set_style_bg_color(btn, lv_palette_darken(LV_PALETTE_BLUE, 2), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_palette_lighten(LV_PALETTE_BLUE, 2), 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text ? text : "");
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
    if (label_out) *label_out = label;
    return btn;
}



/* V21.15.1 BUILD FIX: V17 helpers preserved */
static void v17_color(lv_obj_t *o, uint32_t c);
static lv_obj_t *v17_make_flag(lv_obj_t *parent, const char *txt, int x);

static void v17_color(lv_obj_t *o, uint32_t c)
{
    if (!o) return;
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
}

static lv_style_t lite_status_style;
static bool lite_style_ready;
static void lite_style_init(void)
{
    if (lite_style_ready) return;
    lv_style_init(&lite_status_style);
    lv_style_set_bg_color(&lite_status_style, lv_color_hex(0x202830));
    lv_style_set_bg_opa(&lite_status_style, LV_OPA_COVER);
    lv_style_set_text_color(&lite_status_style, lv_color_white());
    lv_style_set_text_align(&lite_status_style, LV_TEXT_ALIGN_CENTER);
    lv_style_set_pad_top(&lite_status_style, 12);
    lite_style_ready = true;
}
static lv_obj_t *v17_make_flag(lv_obj_t *p, const char *txt, int y)
{
    lite_style_init();
    lv_obj_t *o = lv_label_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &lite_status_style, 0);
    lv_label_set_text(o, txt);
    lv_obj_set_pos(o, 18, y);
    lv_obj_set_size(o, 190, 46);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}
/* KORVO_P19_LABELS: labels de estado independientes de gateway_hmi_task.
 * El timer LVGL ejecuta estas operaciones en el contexto grafico.
 * No se realizan solicitudes de red: solo lectura del snapshot Gateway2. */
static lv_obj_t *p19_make_status_label(lv_obj_t *parent, const char *text, int y)
{
    return v17_make_flag(parent, text, y);
}

/* KORVO_POSTBOOT_FIX01: estado de habilitacion separado de LVGL.
 * El arranque heredado no espera por este indicador. */
static volatile bool s_postboot_gateway_ui_ready = false;

void korvo_hmi_postboot_gateway_ui_enable(void)
{
    s_postboot_gateway_ui_ready = true;
    ESP_LOGI(TAG, "POSTBOOT_FIX01: Gateway/SIP LVGL habilitado despues del arranque heredado");
}

static void p19_gateway_sip_timer(lv_timer_t *t)
{
    (void)t;
    /* No consultar el estado Gateway antes de korvo_gateway_init().
     * La llamada inicial era cada 250 ms desde korvo_hmi_init(). */
    if (!s_postboot_gateway_ui_ready) return;
    static korvo_gateway_status_t gw;
    static int last_ws=-1,last_sip=-1,last_video=-1;
    korvo_gateway_get_status(&gw);
    const int ws=gw.websocket_connected?1:0;
    const int sip=(gw.websocket_connected && gw.sip_registered)?1:0;
    /* VIDEO PAIR remoto aun pendiente: disponibilidad local + pairing general. */
    const int video=(gw.paired && gw.websocket_connected && korvo_video01_ready())?1:0;
    if(s_v17_gateway){
        v17_color(s_v17_gateway,ws?0x0066CC:0x202830);
        lv_obj_set_style_text_color(s_v17_gateway,lv_color_white(),0);
        lv_label_set_recolor(s_v17_gateway,false);
        if(ws!=last_ws)lv_label_set_text(s_v17_gateway,ws?"GW WS: ON":"GW WS: OFF");
    }
    if(s_v17_sip){
        /* KORVO_HMI_CONSOLIDACION03_SIP_VIDEO_INDEPENDIENTE */
        v17_color(s_v17_sip,sip?0x0066CC:0x202830);
        lv_obj_set_style_text_color(s_v17_sip,lv_color_white(),0);
        lv_label_set_recolor(s_v17_sip,false);
        if(sip!=last_sip || video!=last_video){
            char status[48];
            snprintf(status,sizeof(status),"SIP: %s | V: %s",sip?"YES":"NO",video?"OK":"DOWN");
            lv_label_set_text(s_v17_sip,status);
        }
    }
    if(ws!=last_ws || sip!=last_sip || video!=last_video){
        ESP_LOGI("KORVO_VIDEO08","HMI GW=%d SIP=%d VIDEO=%d",ws,sip,video);
        last_ws=ws;last_sip=sip;last_video=video;
    }
}

static void v17_pulse_cb(lv_timer_t *t){(void)t;uint32_t n=lv_tick_get();
    if(s_v17_reader_until && n>=s_v17_reader_until){s_v17_reader_until=0;v17_color(s_v17_reader,0x202830);}
    if(s_v17_door_until && n>=s_v17_door_until){s_v17_door_until=0;v17_color(s_v17_door,0x202830);}
}

/* KORVO_V21_4_MANUAL_DISPLAY_RESYNC
 * Long press on the top status card.  The touch geometry remains logical
 * even when the RGB image is visually shifted.
 */
static void v21_display_resync_long_cb(lv_event_t *e)
{
    (void)e;
    ESP_LOGW(TAG, "TOP CARD LONG PRESS -> DISPLAY RESYNC");

    if (s_v17_location) {
        lv_label_set_text(s_v17_location, "DISPLAY RESYNC...");
    }

    esp_err_t err = bsp_display_manual_resync();

    if (err == ESP_OK) {
        ESP_LOGW(TAG, "TOP CARD DISPLAY RESYNC completed");
    } else {
        ESP_LOGE(TAG, "TOP CARD DISPLAY RESYNC failed: %s", esp_err_to_name(err));
    }

    /* Force LVGL to repaint after the RGB engine was reinitialized. */
    lv_obj_invalidate(lv_screen_active());
}

/* KORVO_V21_6_LCD_FORENSICS
 * Short touch = snapshot the REAL RGB framebuffer(s) to SD.
 * Hold 5 seconds = execute the already validated manual display resync.
 * We decide on RELEASE so a 5-second hold can never also create a capture.
 */
static uint32_t s_v21_6_top_press_ms = 0;
static uint32_t s_v21_6_capture_id = 0;

static void bt_local_set_error(const char *text)
{
    if (!s_bt_error_label) return;
    lv_label_set_text(s_bt_error_label, (text && text[0]) ? text : "--");
}

/* KORVO V22: controles fisicos de volumen y sliders retirados. */

static void __attribute__((unused)) bt_open_cb(lv_event_t *e)
{
    (void)e;
    if (!s_bt_panel) return;
    s_bt_panel_visible = true;
    lv_obj_clear_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_bt_panel);
}

static void bt_back_cb(lv_event_t *e)
{
    (void)e;
    if (!s_bt_panel) return;
    s_bt_panel_visible = false;
    lv_obj_add_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);
}

static void bt_power_cb(lv_event_t *e)
{
    (void)e;
    korvo_bluetooth_config_t cfg = {0};
    esp_err_t err = korvo_bluetooth_get_config(&cfg);
    if (err == ESP_OK) {
        cfg.enabled = !cfg.enabled;
        err = korvo_bluetooth_save_config(&cfg);
    }
    bt_local_set_error(err == ESP_OK ? "--" : esp_err_to_name(err));
}

static void bt_scan_cb(lv_event_t *e)
{
    (void)e;
    esp_err_t err = korvo_bluetooth_scan();
    bt_local_set_error(err == ESP_OK ? "Escaneando dispositivos..." : esp_err_to_name(err));
}

static void bt_link_cb(lv_event_t *e)
{
    (void)e;
    korvo_bluetooth_status_t st = {0};
    korvo_bluetooth_get_status(&st);
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (st.slc_connected || st.connecting) {
        err = korvo_bluetooth_disconnect();
        bt_local_set_error(err == ESP_OK ? "Desconectando HFP..." : esp_err_to_name(err));
        return;
    }

    korvo_bluetooth_config_t cfg = {0};
    if (korvo_bluetooth_get_config(&cfg) == ESP_OK && cfg.peer_mac[0]) {
        err = korvo_bluetooth_connect(cfg.peer_mac);
    }
    bt_local_set_error(err == ESP_OK ? "Conectando HFP..." : esp_err_to_name(err));
}

static void bt_forget_cb(lv_event_t *e)
{
    (void)e;
    esp_err_t err = korvo_bluetooth_forget();
    bt_local_set_error(err == ESP_OK ? "Dispositivo olvidado" : esp_err_to_name(err));
}

static void bt_device_cb(lv_event_t *e)
{
    lv_obj_t *target = lv_event_get_current_target_obj(e);
    for (size_t i = 0; i < KORVO_BT_SCAN_MAX; ++i) {
        /* The whole device row is touchable, not only the small action button.
         * This makes local pairing behave like the web UI and is much easier
         * to use on the 800x480 touch panel. */
        if (target == s_bt_device_btn[i] || target == s_bt_device_row[i]) {
            if (!s_bt_device_mac[i][0]) return;
            esp_err_t err = korvo_bluetooth_connect(s_bt_device_mac[i]);
            bt_local_set_error(err == ESP_OK ? "PAIR / conexion iniciada..." : esp_err_to_name(err));
            return;
        }
    }
}


static void __attribute__((unused)) build_bluetooth_panel(lv_obj_t *screen)
{
    s_bt_panel = lv_obj_create(screen);
    lv_obj_remove_style_all(s_bt_panel);
    lv_obj_set_pos(s_bt_panel, 0, 0);
    lv_obj_set_size(s_bt_panel, BSP_LCD_H_RES, BSP_LCD_V_RES);
    lv_obj_set_style_bg_color(s_bt_panel, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(s_bt_panel, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_bt_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = make_touch_button(s_bt_panel, "< CAMARA", 110, 40, NULL);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 8, 8);
    lv_obj_add_event_cb(back, bt_back_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *title = lv_label_create(s_bt_panel);
    lv_label_set_text(title, "BLUETOOTH");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    s_bt_power_btn = make_touch_button(s_bt_panel, "ENCENDER", 150, 40, &s_bt_power_btn_label);
    lv_obj_align(s_bt_power_btn, LV_ALIGN_TOP_RIGHT, -8, 8);
    lv_obj_add_event_cb(s_bt_power_btn, bt_power_cb, LV_EVENT_CLICKED, NULL);

    s_bt_status_label = lv_label_create(s_bt_panel);
    lv_label_set_text(s_bt_status_label, "BLUETOOTH: --\nPAIR: --\nHFP: --   AUDIO: --");
    lv_obj_set_width(s_bt_status_label, BSP_LCD_H_RES - 24);
    lv_obj_set_style_text_color(s_bt_status_label, lv_color_white(), 0);
    lv_obj_set_style_bg_color(s_bt_status_label, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_bt_status_label, LV_OPA_40, 0);
    lv_obj_set_style_pad_all(s_bt_status_label, 6, 0);
    lv_obj_align(s_bt_status_label, LV_ALIGN_TOP_MID, 0, 56);

    s_bt_scan_btn = make_touch_button(s_bt_panel, "SCAN", 110, 38, &s_bt_scan_btn_label);
    lv_obj_align(s_bt_scan_btn, LV_ALIGN_TOP_LEFT, 8, 112);
    lv_obj_add_event_cb(s_bt_scan_btn, bt_scan_cb, LV_EVENT_CLICKED, NULL);

    s_bt_link_btn = make_touch_button(s_bt_panel, "CONECTAR", 135, 38, &s_bt_link_btn_label);
    lv_obj_align(s_bt_link_btn, LV_ALIGN_TOP_LEFT, 126, 112);
    lv_obj_add_event_cb(s_bt_link_btn, bt_link_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *forget = make_touch_button(s_bt_panel, "OLVIDAR", 100, 38, NULL);
    lv_obj_align(forget, LV_ALIGN_TOP_LEFT, 269, 112);
    lv_obj_add_event_cb(forget, bt_forget_cb, LV_EVENT_CLICKED, NULL);

    s_bt_error_label = lv_label_create(s_bt_panel);
    lv_label_set_text(s_bt_error_label, "--");
    lv_obj_set_width(s_bt_error_label, BSP_LCD_H_RES - 390);
    lv_obj_set_style_text_color(s_bt_error_label, lv_palette_main(LV_PALETTE_ORANGE), 0);
    lv_obj_align(s_bt_error_label, LV_ALIGN_TOP_RIGHT, -8, 122);

    s_bt_list = lv_obj_create(s_bt_panel);
    lv_obj_set_pos(s_bt_list, 8, 158);
    lv_obj_set_size(s_bt_list, BSP_LCD_H_RES - 16, BSP_LCD_V_RES - 166);
    lv_obj_set_style_bg_color(s_bt_list, lv_color_hex(0x18232e), 0);
    lv_obj_set_style_bg_opa(s_bt_list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_bt_list, 1, 0);
    lv_obj_set_style_border_color(s_bt_list, lv_color_hex(0x405466), 0);
    lv_obj_set_style_pad_all(s_bt_list, 4, 0);
    lv_obj_add_flag(s_bt_list, LV_OBJ_FLAG_SCROLLABLE);

    s_bt_list_hint = lv_label_create(s_bt_list);
    lv_label_set_text(s_bt_list_hint, "Pulse SCAN y ponga el dispositivo en modo pairing.");
    lv_obj_set_width(s_bt_list_hint, BSP_LCD_H_RES - 70);
    lv_obj_set_style_text_color(s_bt_list_hint, lv_palette_lighten(LV_PALETTE_GREY, 2), 0);
    lv_obj_set_style_text_align(s_bt_list_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_bt_list_hint, LV_ALIGN_TOP_MID, 0, 24);

    const int row_h = 50;
    for (size_t i = 0; i < KORVO_BT_SCAN_MAX; ++i) {
        lv_obj_t *row = lv_obj_create(s_bt_list);
        lv_obj_set_pos(row, 0, (int)i * row_h);
        lv_obj_set_size(row, BSP_LCD_H_RES - 34, row_h - 3);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x202f3c), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *label = lv_label_create(row);
        lv_label_set_text(label, "--");
        lv_obj_set_width(label, BSP_LCD_H_RES - 190);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 6, 0);

        lv_obj_t *act_label = NULL;
        lv_obj_t *act = make_touch_button(row, "PAIR", 150, 34, &act_label);
        lv_obj_align(act, LV_ALIGN_RIGHT_MID, -6, 0);
        lv_obj_add_event_cb(act, bt_device_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, bt_device_cb, LV_EVENT_CLICKED, NULL);

        s_bt_device_row[i] = row;
        s_bt_device_label[i] = label;
        s_bt_device_btn[i] = act;
        s_bt_device_btn_label[i] = act_label;
        s_bt_device_mac[i][0] = 0;
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_add_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *s_exp04_panel, *s_exp04_bar, *s_exp04_label;
static unsigned s_exp04_last;
static uint32_t s_exp04_end;
static void exp04_timer(lv_timer_t *timer){
    (void)timer;
    unsigned value=ia13_progress(), state=value>>8, pct=value&255u;
    if (!s_exp04_panel) return;
    if (value!=s_exp04_last) {
        s_exp04_last=value;
        if(state==2 || state==3) s_exp04_end=lv_tick_get();
        if(state) {
            lv_obj_remove_flag(s_exp04_panel,LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(s_exp04_panel);
            lv_bar_set_value(s_exp04_bar,(int32_t)pct,LV_ANIM_OFF);
            if(state==1) lv_label_set_text_fmt(s_exp04_label,"PROCESANDO IMAGENES %u%%",pct);
            else lv_label_set_text(s_exp04_label,state==2?"ANALISIS TECNICO FINALIZADO":"ANALISIS INCOMPLETO");
        }
    }
    if(!state || ((state==2 || state==3) && lv_tick_elaps(s_exp04_end)>=2000)) lv_obj_add_flag(s_exp04_panel,LV_OBJ_FLAG_HIDDEN);
}
static void set_message(const char *text)
{
    if (s_message == NULL) {
        return;
    }

    bsp_display_lock(0);
    lv_label_set_text(s_message, text);
    bsp_display_unlock();
}

static void reset_face_track(void)
{
    s_track.valid = false;
    s_track.cx = 0;
    s_track.cy = 0;
    s_track.w = 0;
    s_track.h = 0;
    s_track.stable_samples = 0;
}

/* IA07_SCENE01: aviso visual independiente de la matriz geometrica. */
static bool s_ia07_credential_suspect = false;
void korvo_hmi_credential_suspect(bool suspect)
{
    if (s_ia07_credential_suspect == suspect) return;
    s_ia07_credential_suspect = suspect;
    if (suspect) {
        set_message("POSIBLE FOTO O CREDENCIAL\nIA: ANALISIS EXPERIMENTAL");
    } else {
        /* Forzar restauracion del mensaje normal en la proxima muestra facial. */
        korvo_hmi_face_state_t previous = s_face_state;
        s_face_state = KORVO_HMI_FACE_NONE;
        if (previous == KORVO_HMI_FACE_NONE)
            set_message("POSICIONE SU ROSTRO\nIA: SIN ROSTRO VALIDO");
    }
}

/* IA10_VISUAL01: la misma etiqueta, sin nuevos objetos LVGL. */
static int s_ia10_visual_state = 0;
void korvo_hmi_visual_result(int result)
{
    if (result < 0 || result > 15) result = 3;
    if (s_ia10_visual_state == result) return;
    s_ia10_visual_state = result;
    char msg[96];
    if (result >= 10) {
        snprintf(msg, sizeof(msg), "NO SE MUEVA, VERIFICANDO ROSTRO (%d)", result-10);
        set_message(msg); return;
    }
    if (result >= 4 && result <= 8) {
        snprintf(msg, sizeof(msg), "NO SE MUEVA, REALIZANDO\nANALISIS DE ROSTRO (%d/5)", result-3);
        set_message(msg); return;
    }
    switch (result) {
    case 1: set_message("ANALISIS FINALIZADO\nPUEDE RETIRARSE"); break;
    case 2: set_message("CREDENCIAL DETECTADA\nRETIRESE DE LA CAMARA"); break;
    case 3: set_message("RETIRESE Y VUELVA A INTENTARLO"); break;
    default: set_message("POSICIONE SU ROSTRO"); break;
    }
}

static void set_face_state(korvo_hmi_face_state_t state)
{
    if (s_face_state == state) {
        return;
    }

    s_face_state = state;
    if (s_ia10_visual_state != 0) return;
    if (s_ia07_credential_suspect) return;

    /* KORVO_IA01_HMI_DIAG: estados geometricos existentes, sin detector de parpadeo. */
    switch (state) {
    case KORVO_HMI_FACE_NONE:
        set_message("POSICIONE SU ROSTRO\nIA: SIN ROSTRO VALIDO");
        break;

    case KORVO_HMI_FACE_POSITION:
        set_message("AJUSTE SU ROSTRO\nIA: POSICION / TAMANO");
        break;

    case KORVO_HMI_FACE_HOLD_STILL:
        set_message("ROSTRO LOCALIZADO\nIA: MIDIENDO ESTABILIDAD");
        break;

    case KORVO_HMI_FACE_READY:
        set_message("ROSTRO DETECTADO\nIA: POSICION ESTABLE");
        break;

    default:
        break;
    }
}

/* V21.21 WIFI HEALTH WATCHDOG
 * LOCAL state only: no ping, no scan, no gateway query.
 * Timer reads korvo_network_get_status() once per second and touches LVGL
 * only when the displayed state changes.
 */
static void v21_21_wifi_health_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_v17_location) return;

    static bool last_started = false;
    static bool last_connected = false;
    static bool last_web_ok = false;
    static uint16_t last_reason = 0xFFFF;
    static uint32_t last_disconnects = UINT32_MAX;
    static char last_ip[16] = "";
    static char last_ssid[33] = "";
    static char last_tag[64] = "";

    /* V25-P04 TAG HOST: misma identidad que el formulario web. */
    korvo_gateway_status_t gw = {0};
    korvo_gateway_get_status(&gw);
    const char *tag = gw.local.name[0] ? gw.local.name : "--";
    korvo_network_status_t st = {0};
    if (korvo_network_get_status(&st) != ESP_OK) return;
    bool changed =
        st.started != last_started ||
        st.connected != last_connected ||
        st.last_disconnect_reason != last_reason ||
        st.disconnect_count != last_disconnects ||
        strcmp(last_ip, st.config.ip) != 0 ||
        strcmp(last_ssid, st.config.ssid) != 0 ||
        strcmp(last_tag, tag) != 0 ||
        s_v21_26_web_ok != last_web_ok; /* KORVO_P09_SIN_SIP_BANDERA */

    if (!changed) return;

    last_started = st.started;
    last_connected = st.connected;
    last_web_ok = s_v21_26_web_ok;
    last_reason = st.last_disconnect_reason;
    last_disconnects = st.disconnect_count;
    strlcpy(last_ip, st.config.ip, sizeof(last_ip));
    strlcpy(last_ssid, st.config.ssid, sizeof(last_ssid));
    strlcpy(last_tag, tag, sizeof(last_tag));

    char text[192];
    if (st.connected) {
        snprintf(text, sizeof(text),
                 "IP: %s | HOST: %.63s | SSID: %s | WS: %s | V.2.1.1",
                 st.config.ip[0] ? st.config.ip : "--",
                 tag,
                 st.config.ssid[0] ? st.config.ssid : "--",
                 s_v21_26_web_ok ? "OK" : "FAIL");
    } else if (st.started) {
        snprintf(text, sizeof(text),
                 "IP: -- | HOST: %.63s | SSID: %s | WS: FAIL | V.2.1.1 | LINK DOWN R:%u",
                 tag,
                 st.config.ssid[0] ? st.config.ssid : "--",
                 (unsigned)st.last_disconnect_reason);
    } else {
        snprintf(text, sizeof(text),
                 "IP: -- | HOST: %.63s | SSID: -- | WS: FAIL | V.2.1.1", tag);
    }

    bsp_display_lock(0);
    lv_label_set_text(s_v17_location, text);
    lv_obj_set_style_bg_color(
        s_v17_location,
        st.connected ? lv_color_hex(0x003A66) :
                       (st.started ? lv_color_hex(0x663300) : lv_color_black()),
        0);
    if (!s_bt_panel_visible) lv_obj_move_foreground(s_v17_location);
    if (s_bt_panel_visible && s_bt_panel) lv_obj_move_foreground(s_bt_panel);
    bsp_display_unlock();

    ESP_LOGI(TAG,
             "WIFI HEALTH local: started=%d connected=%d ip=%s ssid=%s reason=%u disconnects=%lu",
             st.started, st.connected,
             st.config.ip, st.config.ssid,
             (unsigned)st.last_disconnect_reason,
             (unsigned long)st.disconnect_count);
}
/* KORVO V22: callback de reproduccion SIP eliminado. */


static unsigned lite_count(lv_obj_t *o)
{
    unsigned n = 1;
    for (uint32_t i=0; i<lv_obj_get_child_count(o); ++i) n += lite_count(lv_obj_get_child(o,i));
    return n;
}
static void lite_mem(const char *stage, lv_obj_t *screen)
{
    ESP_LOGI(TAG, "HMI_LITE01 %s objects=%u internal=%u largest=%u psram=%u", stage,
        lite_count(screen), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
}
void korvo_hmi_init(void)
{
    lv_obj_t *screen = lv_scr_act();
    lite_mem("BEFORE_INIT", screen);

    s_guide = lv_obj_create(screen);
    lv_obj_remove_style_all(s_guide);
    lv_obj_set_size(s_guide, 300, 240); /* V17.4 large ROI */
    lv_obj_set_pos(s_guide, 342, 110); /* V17.6 horizontal only */ /* V17.4 centered ROI */
    lv_obj_set_style_border_width(s_guide, 4, 0);
    lv_obj_set_style_border_color(s_guide, lv_color_white(), 0);
    lv_obj_set_style_border_opa(s_guide, LV_OPA_TRANSP, 0); /* FIX04 */
    lv_obj_set_style_radius(s_guide, 18, 0);
    lv_obj_set_style_bg_opa(s_guide, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_guide, LV_OBJ_FLAG_HIDDEN);

    /*
     * Dynamic ESP-DL face overlay.
     * It is intentionally separate from the fixed portrait guide.
     */
    s_face_box = lv_obj_create(screen);
    lv_obj_remove_style_all(s_face_box);
    lv_obj_set_style_border_width(s_face_box, 2, 0);
    lv_obj_set_style_border_color(s_face_box, lv_color_white(), 0);
    lv_obj_set_style_border_opa(s_face_box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s_face_box, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_face_box, LV_OBJ_FLAG_HIDDEN);

    s_face_center = lv_obj_create(screen);
    lv_obj_remove_style_all(s_face_center);
    lv_obj_set_size(s_face_center, 8, 8);
    lv_obj_set_style_radius(s_face_center, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_face_center, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_face_center, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_face_center, LV_OBJ_FLAG_HIDDEN);

    s_message = lv_label_create(screen);
    lv_label_set_text(s_message, "POSICIONE SU ROSTRO");
    lv_obj_set_style_text_color(s_message, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_message, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_message, LV_OPA_70, 0);
    lv_obj_set_style_pad_all(s_message, 3, 0);
    lv_obj_set_width(s_message, 480);
    lv_obj_set_pos(s_message, 260, 433); /* V17.6 horizontal only */ /* V17.4 */
    /* EXP04: panel independiente, visible solo durante el analisis. */
    s_exp04_panel=lv_obj_create(screen);
    lv_obj_set_size(s_exp04_panel,480,46);
    lv_obj_set_pos(s_exp04_panel,260,433);
    lv_obj_set_style_pad_all(s_exp04_panel,4,0);
    lv_obj_set_style_bg_color(s_exp04_panel,lv_color_black(),0);
    lv_obj_remove_flag(s_exp04_panel,LV_OBJ_FLAG_SCROLLABLE);
    s_exp04_label=lv_label_create(s_exp04_panel);
    lv_obj_set_style_text_color(s_exp04_label,lv_color_white(),0);
    lv_obj_align(s_exp04_label,LV_ALIGN_TOP_MID,0,0);
    s_exp04_bar=lv_bar_create(s_exp04_panel);
    lv_obj_set_size(s_exp04_bar,360,12);
    lv_obj_align(s_exp04_bar,LV_ALIGN_BOTTOM_MID,0,-4);
    lv_bar_set_range(s_exp04_bar,0,100);
    lv_obj_add_flag(s_exp04_panel,LV_OBJ_FLAG_HIDDEN);
    lv_timer_create(exp04_timer,100,NULL);

    /* KORVO_PERF01: barra horizontal inmediatamente bajo el video 400x300
     * (viewport x=292..692, y=80..380). No toca el canvas. */
    s_perf_bar = lv_label_create(screen);
    lv_label_set_text(s_perf_bar, "FPS:-- | CPU0:-- | CPU1:-- | HMI:--ms");
    lv_obj_set_pos(s_perf_bar, 260, 408);
    lv_obj_set_size(s_perf_bar, 480, 25);
    lv_obj_set_style_bg_color(s_perf_bar, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_perf_bar, LV_OPA_70, 0);
    lv_obj_set_style_text_color(s_perf_bar, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_perf_bar, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_perf_bar, 3, 0);
    lv_obj_clear_flag(s_perf_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_timer_create(korvo_perf_timer_cb, 1000, NULL);

    /* V17 compact layout */
    s_v17_location=lv_label_create(screen); lv_label_set_text(s_v17_location,"IP: -- | HOST: KORVO-01 | SSID: --");
    lv_obj_set_width(s_v17_location,760); lv_obj_set_style_text_color(s_v17_location,lv_color_white(),0);
    lv_obj_set_style_text_align(s_v17_location,LV_TEXT_ALIGN_CENTER,0); lv_obj_set_style_bg_color(s_v17_location,lv_color_black(),0);
    lv_obj_set_style_bg_opa(s_v17_location,LV_OPA_70,0); lv_obj_set_style_pad_all(s_v17_location,6,0);
    lv_obj_align(s_v17_location,LV_ALIGN_TOP_MID,0,6);
    lv_timer_create(v21_21_wifi_health_cb, 1000, NULL); /* V21.21 local WiFi health */
s_v17_gateway=p19_make_status_label(screen,"GW WS: OFF",70);
    s_v17_sip=p19_make_status_label(screen,"SIP: NO | V: DOWN",120);
    lv_label_set_recolor(s_v17_sip, true);
    s_v17_reader=v17_make_flag(screen,"LECTOR",170);
    s_v17_door=v17_make_flag(screen,"PUERTA",220);
    s_v17_sd=v17_make_flag(screen,"SD CARD",270);
    s_v17_bt=v17_make_flag(screen,"BLUETOOTH",320);
    lv_obj_add_flag(s_v17_bt, LV_OBJ_FLAG_HIDDEN);
    /* HMI_LITE01: passive display. */
    lv_timer_create(v17_pulse_cb,100,NULL);
    lv_timer_create(p19_gateway_sip_timer, 250, NULL); /* KORVO_P19_LABELS */
    /* V21.16 RESTORE MAIN HMI BUTTONS */
    if (s_v17_sip) {
    }
    s_motion_diag = NULL;
    lite_mem("AFTER_INDICATORS", screen);

    /* KORVO_V17_8_VISUAL_HMI: SD card */
    s_storage_card = lv_obj_create(screen);
    /* V21.24.1 SD DETAIL LAYOUT
     * Card detail immediately below SD status button.
     * Keep existing X/width; use freed Bluetooth vertical space.
     */
    if (s_v17_sd_btn) {
        lv_coord_t sd_bottom = lv_obj_get_y(s_v17_sd_btn) + lv_obj_get_height(s_v17_sd_btn);
        lv_obj_set_y(s_storage_card, sd_bottom + 4);
        lv_coord_t detail_h = 480 - (sd_bottom + 4) - 8;
        if (detail_h < 100) detail_h = 100;
        lv_obj_set_height(s_storage_card, detail_h);
    }
    /* V21.23: SD keeps width, gains vertical space; real LVGL columns. */
s_v21_23_sd_keys=lv_label_create(s_storage_card);
    s_v21_23_sd_vals=lv_label_create(s_storage_card);
    lv_obj_set_pos(s_v21_23_sd_keys, 10, 28);
    lv_obj_set_pos(s_v21_23_sd_vals, 102, 28);
    lv_obj_set_style_text_color(s_v21_23_sd_keys,lv_color_white(),0);
    lv_obj_set_style_text_color(s_v21_23_sd_vals,lv_color_white(),0);
    lv_obj_set_style_text_line_space(s_v21_23_sd_keys, 4, 0);
    lv_obj_set_style_text_line_space(s_v21_23_sd_vals, 4, 0);
    lv_label_set_text(s_v21_23_sd_keys,"SD\nSistema\nEstructura\nUsado\nLibre");
    lv_label_set_text(s_v21_23_sd_vals,"--\n--\n--\n--\n--");
    lv_obj_remove_style_all(s_storage_card);
    lv_obj_set_size(s_storage_card, 190, 150);
    lv_obj_set_pos(s_storage_card, 18, 320);
    lv_obj_set_style_bg_color(s_storage_card, lv_color_hex(0x202830), 0);
    lv_obj_set_style_bg_opa(s_storage_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_storage_card, 1, 0);
    lv_obj_set_style_border_color(s_storage_card, lv_color_hex(0x506070), 0);
    lv_obj_set_style_radius(s_storage_card, 8, 0);
    lv_obj_clear_flag(s_storage_card, LV_OBJ_FLAG_SCROLLABLE);

    //s_storage_card_label = lv_label_create(s_storage_card);
    //lv_obj_set_width(s_storage_card_label, 236);
    //lv_obj_set_style_text_color(s_storage_card_label, lv_color_white(), 0);
    //lv_obj_set_style_text_align(s_storage_card_label, LV_TEXT_ALIGN_LEFT, 0);
    //lv_obj_set_style_pad_all(s_storage_card_label, 7, 0);
    //lv_label_set_text(s_storage_card_label,
    //                  "SD         : --\n"
    //                  "SISTEMA    : --\n"
    //                  "ESTRUCTURA : --\n"
    //                 "USADO      : -- MB\n"
    //                  "LIBRE      : -- MB");
    //lv_obj_center(s_storage_card_label);

    s_storage_diag = s_storage_card;
    s_gateway_footer = NULL;

    /* KORVO V22: pantalla sin controles de audio. */
    /* HMI_LITE01: Bluetooth panel not instantiated. */
    /* V21.9_1_LOCK_APPLIED */
    korvo_lock_hmi_no_scroll();

    /* V1.3.19: visual screensaver removed. Camera/motion/watchdog chain remains untouched. */

    reset_face_track();
    s_face_state = KORVO_HMI_FACE_NONE;

    lite_mem("AFTER_INIT", screen);
    ESP_LOGI(TAG, "Access HMI initialized");
}

void korvo_hmi_update_video_resolution(uint16_t width, uint16_t height)
{
    if (!s_video_resolution) return;
    char text[32];
    snprintf(text, sizeof(text), "%ux%u", (unsigned)width, (unsigned)height);
    bsp_display_lock(0);
    lv_label_set_text(s_video_resolution, text);
    if (!s_bt_panel_visible) lv_obj_move_foreground(s_video_resolution);
    if (s_bt_panel_visible && s_bt_panel) lv_obj_move_foreground(s_bt_panel);
    bsp_display_unlock();
}

void korvo_hmi_sleep(void)
{
    /* V1.3.19: no visual screensaver. Keep this entry point because motion/camera
     * logic already depends on it; do not disturb the proven camera/watchdog chain. */
    s_awake = false;
}

void korvo_hmi_wake(void)
{
    s_awake = true;
    reset_face_track();
    s_face_state = KORVO_HMI_FACE_POSITION;
    s_ia10_visual_state = 0;
    set_message("POSICIONE SU ROSTRO");
}

void korvo_hmi_no_face(void)
{
    /*
     * Losing the face invalidates READY immediately. This is deliberately
     * separate from the 10 s LCD timeout.
     */
    reset_face_track();
    korvo_hmi_hide_face_track();

    if (s_awake) {
        set_face_state(KORVO_HMI_FACE_POSITION);
    } else {
        s_face_state = KORVO_HMI_FACE_NONE;
    }
}

void korvo_hmi_hide_face_track(void)
{
    if (s_face_box == NULL || s_face_center == NULL) {
        return;
    }

    bsp_display_lock(0);
    lv_obj_add_flag(s_face_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_face_center, LV_OBJ_FLAG_HIDDEN);
    bsp_display_unlock();
}

void korvo_hmi_track_face(const face_detection_t *face,
                          uint16_t camera_width,
                          uint16_t camera_height)
{
    if (!s_awake || face == NULL || !face->detected ||
        camera_width == 0 || camera_height == 0 ||
        s_face_box == NULL || s_face_center == NULL) {
        korvo_hmi_hide_face_track();
        return;
    }

    int x1 = face->x1;
    int y1 = face->y1;
    int x2 = face->x2;
    int y2 = face->y2;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= camera_width) x2 = camera_width - 1;
    if (y2 >= camera_height) y2 = camera_height - 1;

    if (x2 <= x1 || y2 <= y1) {
        korvo_hmi_hide_face_track();
        return;
    }

    /*
     * ESP-DL coordinates are in camera-frame space.
     * Map them to the LCD canvas. The current project uses rotation=0 in
     * normal operation; this mapping follows the aspect-fit dimensions.
     */
    const int video_w = 480;
    const int video_h = 360;
    const int video_x = 260;
    const int video_y = 48;
    int sx1 = video_x + (x1 * video_w) / camera_width;
    int sy1 = video_y + (y1 * video_h) / camera_height;
    int sx2 = video_x + (x2 * video_w) / camera_width;
    int sy2 = video_y + (y2 * video_h) / camera_height;

    int box_w = sx2 - sx1;
    int box_h = sy2 - sy1;
    int center_x = sx1 + box_w / 2;
    int center_y = sy1 + box_h / 2;

    bsp_display_lock(0);

    lv_obj_set_pos(s_face_box, sx1, sy1);
    lv_obj_set_size(s_face_box, box_w, box_h);
    lv_obj_clear_flag(s_face_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_pos(s_face_center, center_x - 4, center_y - 4);
    lv_obj_clear_flag(s_face_center, LV_OBJ_FLAG_HIDDEN);

    /* Keep diagnostics and instructions above the video canvas. */
    lv_obj_move_foreground(s_guide);
    lv_obj_move_foreground(s_face_box);
    lv_obj_move_foreground(s_face_center);
    lv_obj_move_foreground(s_message);
    if(s_v17_location) lv_obj_move_foreground(s_v17_location);
    if(s_perf_bar) lv_obj_move_foreground(s_perf_bar);
    if(s_exp04_panel && !lv_obj_has_flag(s_exp04_panel,LV_OBJ_FLAG_HIDDEN)) lv_obj_move_foreground(s_exp04_panel);
    if (s_motion_diag != NULL) {
        lv_obj_move_foreground(s_motion_diag);
    }
    if (s_storage_diag != NULL && !s_bt_panel_visible) {
        lv_obj_move_foreground(s_storage_diag);
    }
    if (s_gateway_footer != NULL && !s_bt_panel_visible) {
        lv_obj_move_foreground(s_gateway_footer);
    }

    /* V21.14: active configuration overlay owns the screen.
     * MAIN cards (including SD/storage diagnostics) may update their data,
     * but they are never allowed to remain above Wi-Fi/Bluetooth. */
    if (s_bt_panel_visible && s_bt_panel != NULL) {
        lv_obj_move_foreground(s_bt_panel);
    }

    bsp_display_unlock();
}

void korvo_hmi_update_face(const face_detection_t *face,
                           uint16_t camera_width,
                           uint16_t camera_height)
{
    if (!s_awake || face == NULL || !face->detected ||
        camera_width == 0 || camera_height == 0) {
        return;
    }

    int face_w = face->x2 - face->x1;
    int face_h = face->y2 - face->y1;

    if (face_w <= 0 || face_h <= 0) {
        reset_face_track();
        set_face_state(KORVO_HMI_FACE_POSITION);
        return;
    }

    int face_cx = face->x1 + face_w / 2;
    int face_cy = face->y1 + face_h / 2;

    bool centered_x =
        face_cx > (int)(camera_width * FACE_CENTER_X_MIN_PERCENT / 100) &&
        face_cx < (int)(camera_width * FACE_CENTER_X_MAX_PERCENT / 100);

    bool centered_y =
        face_cy > (int)(camera_height * FACE_CENTER_Y_MIN_PERCENT / 100) &&
        face_cy < (int)(camera_height * FACE_CENTER_Y_MAX_PERCENT / 100);

    bool close_enough =
        face_w > (int)(camera_width * FACE_MIN_W_PERCENT / 100) &&
        face_h > (int)(camera_height * FACE_MIN_H_PERCENT / 100);

    int aspect_percent = (face_w * 100) / face_h;
    bool plausible_aspect =
        aspect_percent >= FACE_ASPECT_MIN_PERCENT &&
        aspect_percent <= FACE_ASPECT_MAX_PERCENT;

    /*
     * Geometry gate: an ESP-DL candidate may wake the screen, but it cannot
     * accumulate READY stability unless it looks like a usable face crop.
     */
    bool geometry_ok = centered_x && centered_y &&
                       close_enough && plausible_aspect;

    if (!geometry_ok) {
        reset_face_track();
        set_face_state(KORVO_HMI_FACE_POSITION);
        return;
    }

    bool stable = false;

    if (s_track.valid) {
        int dx = abs(face_cx - s_track.cx);
        int dy = abs(face_cy - s_track.cy);
        int dw = abs(face_w - s_track.w);
        int dh = abs(face_h - s_track.h);

        int max_dx = (int)(camera_width * STABLE_CENTER_DELTA_X_PERCENT / 100);
        int max_dy = (int)(camera_height * STABLE_CENTER_DELTA_Y_PERCENT / 100);
        int max_dw = (s_track.w * STABLE_SIZE_DELTA_PERCENT) / 100;
        int max_dh = (s_track.h * STABLE_SIZE_DELTA_PERCENT) / 100;

        if (max_dw < 1) max_dw = 1;
        if (max_dh < 1) max_dh = 1;

        stable = dx <= max_dx &&
                 dy <= max_dy &&
                 dw <= max_dw &&
                 dh <= max_dh;
    }

    if (!s_track.valid) {
        s_track.stable_samples = 1;
    } else if (stable) {
        if (s_track.stable_samples < READY_STABLE_SAMPLES) {
            s_track.stable_samples++;
        }
    } else {
        /*
         * The face is valid but moving. Start stability accumulation again.
         */
        s_track.stable_samples = 1;
    }

    s_track.valid = true;
    s_track.cx = face_cx;
    s_track.cy = face_cy;
    s_track.w = face_w;
    s_track.h = face_h;

    if (s_track.stable_samples >= READY_STABLE_SAMPLES) {
        set_face_state(KORVO_HMI_FACE_READY);
    } else {
        set_face_state(KORVO_HMI_FACE_HOLD_STILL);
    }

    ESP_LOGI(TAG,
             "FACE MATRIX geom=%d stable=%d samples=%lu/%d center=%d,%d size=%dx%d aspect=%d%%",
             geometry_ok,
             stable,
             (unsigned long)s_track.stable_samples,
             READY_STABLE_SAMPLES,
             face_cx, face_cy, face_w, face_h, aspect_percent);
}

void korvo_hmi_update_motion(uint32_t motion_percent_x10,
                             bool moving,
                             uint32_t idle_ms,
                             uint32_t sleep_ms)
{
    if (s_motion_diag == NULL) {
        return;
    }

    uint32_t pct_whole = motion_percent_x10 / 10U;
    uint32_t pct_frac = motion_percent_x10 % 10U;
    uint32_t idle_tenths = idle_ms / 100U;
    uint32_t sleep_tenths = sleep_ms / 100U;
    uint32_t remain_ms = (idle_ms >= sleep_ms) ? 0U : sleep_ms - idle_ms;
    uint32_t remain_tenths = remain_ms / 100U;

    char text[160];
    snprintf(text, sizeof(text),
             "MOVIMIENTO: %lu.%lu%%\n"
             "ESTADO: %s\n"
             "INACTIVO: %lu.%lu / %lu.%lu s\n"
             "APAGADO EN: %lu.%lu s",
             (unsigned long)pct_whole,
             (unsigned long)pct_frac,
             moving ? "MOVIMIENTO" : "SIN MOVIMIENTO",
             (unsigned long)(idle_tenths / 10U),
             (unsigned long)(idle_tenths % 10U),
             (unsigned long)(sleep_tenths / 10U),
             (unsigned long)(sleep_tenths % 10U),
             (unsigned long)(remain_tenths / 10U),
             (unsigned long)(remain_tenths % 10U));

    bsp_display_lock(0);
    lv_label_set_text(s_motion_diag, text);
    if (!s_bt_panel_visible) lv_obj_move_foreground(s_motion_diag);
    if (s_bt_panel_visible && s_bt_panel) lv_obj_move_foreground(s_bt_panel);
    bsp_display_unlock();

}


void korvo_hmi_update_storage(bool sd_ok,
                              bool fs_ok,
                              bool structure_ok,
                              int storage_state,
                              uint64_t used_bytes,
                              uint64_t free_bytes)
{
    /* HMI_STABILITY_FIX01: serialize all SD LVGL operations. */
    if (!bsp_display_lock(0)) return;
    if(s_v21_23_sd_keys && s_v21_23_sd_vals){
        char v[128];
        double u=(double)used_bytes/(1024.0*1024.0*1024.0);
        double fr=(double)free_bytes/(1024.0*1024.0*1024.0);
        lv_label_set_text(s_v21_23_sd_keys,"SD\nSistema\nEstructura\nUsado\nLibre");
        snprintf(v,sizeof(v),"%s\n%s\n%s\n%.2f GB\n%.2f GB",
                 sd_ok?"OK":"FALLO",fs_ok?"OK":"FALLO",
                 structure_ok?"OK":"FALLO",u,fr);
        lv_label_set_text(s_v21_23_sd_vals,v);
    }
    if (!s_v17_sd_btn && !s_storage_card_label && !s_v17_sd) {
        bsp_display_unlock();
        return;
    }

    const char *sd_txt = sd_ok ? "OK" : "ERR";
    const char *fs_txt = fs_ok ? "OK" : "ERR";
    const char *dir_txt = structure_ok ? "OK" : "ERR";

    unsigned long long used_mb =
        (unsigned long long)(used_bytes / (1024ULL * 1024ULL));
    unsigned long long free_mb =
        (unsigned long long)(free_bytes / (1024ULL * 1024ULL));

    char card_text[128];
    snprintf(card_text, sizeof(card_text),
             "SD         : %s\n"
             "SISTEMA    : %s\n"
             "ESTRUCTURA : %s\n"
             "USADO      : %llu MB\n"
             "LIBRE      : %llu MB",
             sd_txt, fs_txt, dir_txt, used_mb, free_mb);


    if (s_v17_sd_btn) {
        lv_obj_set_style_bg_color(s_v17_sd_btn,
            (sd_ok && fs_ok && structure_ok && storage_state == 1)
            ? lv_palette_darken(LV_PALETTE_BLUE, 2)
            : ((storage_state == 2 || storage_state == 3)
               ? lv_palette_main(LV_PALETTE_ORANGE)
               : lv_color_hex(0x26313B)), 0);
    }

    if (s_storage_card_label) {
        lv_label_set_text(s_storage_card_label, card_text);
        if (!s_bt_panel_visible && s_storage_card)
            lv_obj_move_foreground(s_storage_card);
        if (s_bt_panel_visible && s_bt_panel)
            lv_obj_move_foreground(s_bt_panel);
    }

    if (s_v17_sd_btn && !s_bt_panel_visible)
        lv_obj_move_foreground(s_v17_sd_btn);
    if (s_bt_panel_visible && s_bt_panel)
        lv_obj_move_foreground(s_bt_panel);

    /* Blue only when the complete SD condition is healthy. */
    if(s_v17_sd){
        v17_color(s_v17_sd,(sd_ok&&fs_ok&&structure_ok)?0x003A66:
                            (sd_ok?0x8A4B08:0x202830));
    }
    bsp_display_unlock();
}


void korvo_hmi_update_bluetooth(const korvo_bluetooth_status_t *bt)
{
    if (!bt) return;
    bsp_display_lock(0);
    if(!bt->enabled) v17_color(s_v17_bt,0x202830);
    else if(bt->audio_connected) v17_color(s_v17_bt,0x008844);
    else if(bt->slc_connected) v17_color(s_v17_bt,0x0088AA);
    else if(bt->paired) v17_color(s_v17_bt,0x0055CC);
    else v17_color(s_v17_bt,0x404080);
    bsp_display_unlock();

    /* The detailed Bluetooth screen is hidden during normal camera operation.
     * Do not churn LVGL labels/rows every 500 ms while it is hidden; the footer
     * is updated separately and the panel refreshes immediately after opening. */
    if (!s_bt_panel_visible) return;

    char status[256];
    const char *peer_name = bt->peer_name[0] ? bt->peer_name :
                            (bt->peer_mac[0] ? bt->peer_mac : "--");
    const char *power = bt->enabled ? "ENCENDIDO" : "APAGADO";
    const char *pair = bt->paired ? "PAREADO" :
                       (bt->peer_mac[0] ? "PAIR EN PROCESO" : "SIN PAIR");
    const char *audio = bt->audio_connected ? "CONECTADO" : "DESCONECTADO";

    snprintf(status, sizeof(status),
             "BLUETOOTH: %s\nPAIR: %s - %.64s\nHFP: %s   AUDIO: %s",
             power, pair, peer_name,
             bt->slc_connected ? "CONECTADO" : (bt->connecting ? "CONECTANDO" : "DESCONECTADO"),
             audio);

    bsp_display_lock(0);
    /* KORVO V22.1: sin sincronizacion de sliders de audio. */
    if (s_bt_status_label) lv_label_set_text(s_bt_status_label, status);
    if (s_bt_power_btn_label) lv_label_set_text(s_bt_power_btn_label, bt->enabled ? "APAGAR" : "ENCENDER");
    if (s_bt_scan_btn_label) lv_label_set_text(s_bt_scan_btn_label, bt->scanning ? "ESCANEANDO..." : "SCAN");
    if (s_bt_link_btn_label) {
        lv_label_set_text(s_bt_link_btn_label,
                          bt->slc_connected ? "DESCONECTAR" :
                          (bt->connecting ? "CONECTANDO..." : "CONECTAR"));
    }
    if (s_bt_error_label) {
        if (bt->last_error[0]) lv_label_set_text(s_bt_error_label, bt->last_error);
        else if (bt->scanning) lv_label_set_text(s_bt_error_label, "Buscando dispositivos...");
        else lv_label_set_text(s_bt_error_label, "--");
    }
    if (s_bt_list_hint) {
        if (bt->device_count == 0) {
            lv_label_set_text(s_bt_list_hint, bt->scanning ? "Buscando dispositivos Bluetooth..." :
                              "Pulse SCAN y ponga el dispositivo en modo pairing.");
            lv_obj_clear_flag(s_bt_list_hint, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_bt_list_hint, LV_OBJ_FLAG_HIDDEN);
        }
    }

    for (size_t i = 0; i < KORVO_BT_SCAN_MAX; ++i) {
        if (!s_bt_device_row[i]) continue;
        if (i < bt->device_count) {
            const korvo_bluetooth_device_t *d = &bt->devices[i];
            char row_text[160];
            snprintf(row_text, sizeof(row_text), "%.63s\n%.17s   RSSI %d dBm",
                     d->name[0] ? d->name : "--", d->mac, d->rssi);
            lv_label_set_text(s_bt_device_label[i], row_text);

            size_t n = strlen(d->mac);
            if (n >= sizeof(s_bt_device_mac[i])) n = sizeof(s_bt_device_mac[i]) - 1;
            memcpy(s_bt_device_mac[i], d->mac, n);
            s_bt_device_mac[i][n] = 0;

            bool same_peer = bt->peer_mac[0] && !strcmp(bt->peer_mac, d->mac);
            bool connected = bt->slc_connected && same_peer;
            bool connecting = bt->connecting && same_peer;
            bool paired = bt->paired && same_peer;
            lv_label_set_text(s_bt_device_btn_label[i],
                              connected ? "CONECTADO" :
                              (connecting ? "CONECTANDO..." :
                               (paired ? "CONECTAR" : "PAIR / CONECTAR")));
            if (connected || connecting) lv_obj_clear_flag(s_bt_device_btn[i], LV_OBJ_FLAG_CLICKABLE);
            else lv_obj_add_flag(s_bt_device_btn[i], LV_OBJ_FLAG_CLICKABLE);
            lv_obj_clear_flag(s_bt_device_row[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            s_bt_device_mac[i][0] = 0;
            lv_obj_add_flag(s_bt_device_row[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (s_bt_panel_visible && s_bt_panel) lv_obj_move_foreground(s_bt_panel);
    bsp_display_unlock();
}

void korvo_hmi_update_gateway_status(const char *room,const char *gateway_name,bool gateway_ok,bool control_ok,
 bool sip_registered,const char *sip_state,bool bt_enabled,bool bt_paired,bool bt_connected,const char *bt_peer)
{
    (void)room;(void)gateway_name;(void)control_ok;(void)sip_registered;(void)sip_state;(void)bt_peer;
    bsp_display_lock(0); /* Gateway painted below by canonical V6.3 state logic. */
    if(!bt_enabled)v17_color(s_v17_bt,0x202830); else if(bt_connected)v17_color(s_v17_bt,0x0088AA);
    else if(bt_paired)v17_color(s_v17_bt,0x0055CC); else v17_color(s_v17_bt,0x404080);
    if (s_bt_panel_visible && s_bt_panel) {
        lv_obj_move_foreground(s_bt_panel);
    }
    bsp_display_unlock();

    /* V21.23 presentation only: no network polling here. */
    korvo_gateway_status_t gw = {0};
    korvo_gateway_get_status(&gw);
    uint32_t gw_color = v63_gateway_flag_color(gw.paired,
        gateway_ok || gw.websocket_connected,
        gw.remote_map_ok, control_ok, gateway_ok);
    /* P13: SIP visual se actualiza exclusivamente con estado de Gateway2. */
    (void)sip_registered;
    (void)sip_state;
    if(s_v17_gateway) {
        bsp_display_lock(0);
        v17_color(s_v17_gateway, gw_color);
        bsp_display_unlock();
    }
}
void korvo_hmi_update_location(const char *ip,const char *host){
    if (!s_v17_location) {
        return;
    }
    uint32_t hs=bsp_display_get_health_state();
    const char *ht=(hs==0)?"INICIO":((hs==1)?"OK":"FALLA");
    char t[208];
    snprintf(t,sizeof(t),"IP: %.15s | HOST: %.63s | VSYNC: %lu | DMA: %lu | LCD:%s | ERR:%lu",
             (ip&&ip[0])?ip:"--",(host&&host[0])?host:"--",
             (unsigned long)bsp_display_get_vsync_count(),
             (unsigned long)bsp_display_get_dma_count(),
             ht,(unsigned long)bsp_display_get_fault_count());
    bsp_display_lock(0);lv_label_set_text(s_v17_location,t);lv_obj_move_foreground(s_v17_location);
    if (s_bt_panel_visible && s_bt_panel) {
        lv_obj_move_foreground(s_bt_panel);
    }
    bsp_display_unlock();
}
void korvo_hmi_pulse_reader(void){bsp_display_lock(0);v17_color(s_v17_reader,0x0066CC);

s_v17_reader_until=lv_tick_get()+700;bsp_display_unlock();}
void korvo_hmi_pulse_door(void){bsp_display_lock(0);v17_color(s_v17_door,0xCC7700);s_v17_door_until=lv_tick_get()+900;bsp_display_unlock();}

korvo_hmi_face_state_t korvo_hmi_face_state(void)
{
    return s_face_state;
}


/* ===== KORVO V21.26 SAFE STATE ENGINE ===== */
void korvo_hmi_update_webserver(bool ok)
{
    s_v21_26_web_ok = ok;
}

void korvo_hmi_update_sd_button(bool sd_ok, bool fs_ok, bool structure_ok)
{
    if (!s_v17_sd) return;
    bsp_display_lock(0);
    if (!sd_ok) {
        v17_color(s_v17_sd, K26_GRAY);
    } else if (!fs_ok || !structure_ok) {
        v17_color(s_v17_sd, K26_ORANGE);
    } else {
        v17_color(s_v17_sd, K26_BLUE);
    }
    bsp_display_unlock();
}

/* KORVO_V25_P02_GATEWAY_SIP_HMI: live Gateway2 SIP status; no local SIP reads. */
/* KORVO_P14B_SIP_DIRECTO: estado SIP recibido desde main.c (Gateway2). */
void korvo_hmi_update_gateway_sip(bool websocket_connected,
                                  bool registered, const char *state)
{
    /* KORVO_P19_LABELS: la etiqueta SIP se actualiza exclusivamente
       desde p19_gateway_sip_timer() en el hilo LVGL. */
    (void)websocket_connected; (void)registered; (void)state;
}

/* KORVO_V6_3_GATEWAY_FLAG_DICTIONARY */
/* Pure presentation logic. Does not gate pairing, GPIO or door commands. */
static uint32_t v63_gateway_flag_color(bool configured, bool visible,
                                      bool map_ok, bool control_ok, bool gateway_ready)
{
    if (!configured || !visible) return K26_GRAY;
    korvo_gateway_status_t gw = {0};
    korvo_gateway_get_status(&gw);
    if (gw.dictionary_state == KORVO_DICT_MISMATCH) return K26_RED;
    if (!map_ok || !control_ok || !gateway_ready ||
        gw.dictionary_state != KORVO_DICT_OK) return K26_ORANGE;
    return K26_BLUE;
}

/* KORVO_V21_27_GATEWAY_STATE
 * Estado base: GRIS=no visible, NARANJO=visible/incompleto, AZUL=READY.
 * Verde parpadeante se reserva para actividad real posterior.
 */
void korvo_hmi_update_gateway_button(bool configured,
                                     bool visible,
                                     bool map_ok,
                                     bool control_ok,
                                     bool gateway_ready)
{
    /* KORVO_P19_LABELS: evita escrituras LVGL desde tareas ajenas.
       La etiqueta GW se actualiza en el temporizador LVGL. */
    (void)configured; (void)visible; (void)map_ok;
    (void)control_ok; (void)gateway_ready;
    (void)v63_gateway_flag_color; /* preservar helper sin warning unused */
}
