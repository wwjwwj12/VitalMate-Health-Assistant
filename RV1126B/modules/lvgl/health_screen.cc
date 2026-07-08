#include "health_screen.h"
#include "ui.h"
#include "ui_passing.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <strings.h>
#include <mutex>
#include <vector>

/* BLE 操作回调 (由 lvgl_thread.cc 赋值) */
health_ble_cmd_cb g_health_cb_start_collect = nullptr;
health_ble_cmd_cb g_health_cb_stop_collect  = nullptr;
health_ble_cmd_cb g_health_cb_bp_measure    = nullptr;
health_ble_cmd_cb g_health_cb_batt_query    = nullptr;
health_ble_cmd_cb g_health_cb_stop_bp       = nullptr;
health_ble_state_cb g_health_cb_is_ble_ok   = nullptr;

/* ========== 颜色主题 ========== */
#define C_BG           lv_color_hex(0x0D1B2A)
#define C_CARD         lv_color_hex(0x1B2838)
#define C_CARD_BORDER  lv_color_hex(0x2A3F5A)
#define C_TEXT         lv_color_hex(0xE0E8F0)
#define C_DIM          lv_color_hex(0x7B8FA0)
#define C_ACCENT       lv_color_hex(0x3B82F6)
#define C_GREEN        lv_color_hex(0x22C55E)
#define C_RED          lv_color_hex(0xEF4444)
#define C_ORANGE       lv_color_hex(0xF59E0B)
#define C_CHART_LINE   lv_color_hex(0xEC4899)

#define W 1024
#define H 600
#define CHART_PTS 120

/* ========== 全局控件 ========== */
static lv_obj_t* s_screen       = nullptr;
static lv_obj_t* s_batt_pct     = nullptr;
static lv_obj_t* s_batt_fill    = nullptr;
static lv_obj_t* s_val_hr = nullptr, *s_val_spo2 = nullptr, *s_val_temp = nullptr;
static lv_obj_t* s_st_hr = nullptr, *s_st_spo2 = nullptr, *s_st_temp = nullptr;
static lv_obj_t* s_val_bps = nullptr, *s_val_bpd = nullptr, *s_bp_st = nullptr;
static lv_obj_t* s_ble_dot = nullptr, *s_ble_lbl = nullptr;
static lv_obj_t* s_chart = nullptr;
static lv_chart_series_t* s_chart_series = nullptr;

static bool s_ble_ok = false;

/* ── 应答 & 自动停止状态 ── */
static lv_obj_t* s_btn_start  = nullptr;  /* 开始采集按钮 */
static lv_obj_t* s_btn_stop   = nullptr;  /* 停止采集按钮 */
static lv_obj_t* s_btn_bp     = nullptr;  /* 血压测量按钮 */
static lv_obj_t* s_btn_bp_stop = nullptr; /* 停止血压按钮 */
static lv_obj_t* s_lbl_collecting = nullptr; /* "正在采集" 文本 */

enum CmdState { CMD_IDLE, CMD_WAITING, CMD_ACTIVE };
static CmdState s_coll_state = CMD_IDLE;  /* 采集状态: 等待应答→采集中 */
static CmdState s_bp_state   = CMD_IDLE;  /* 血压状态: 等待应答→测量中 */


static void set_status(lv_obj_t* l, int v, int lo, int hi) {
    if      (v < lo) { lv_label_set_text(l, "偏低"); lv_obj_set_style_text_color(l, C_ORANGE, 0); }
    else if (v > hi) { lv_label_set_text(l, "偏高"); lv_obj_set_style_text_color(l, C_RED, 0); }
    else             { lv_label_set_text(l, "正常"); lv_obj_set_style_text_color(l, C_GREEN, 0); }
}

/* ========== 线程安全: BLE 数据 → UI 更新缓冲 ========== */
static std::mutex s_mtx;
static int  s_p_hr     = 0;
static int  s_p_spo2   = 0;
static int  s_p_batt   = -1;
static int  s_p_bp_sys = 0;
static int  s_p_bp_dia = 0;
static float s_p_temp  = 0;
static bool s_f_hr    = false;
static bool s_f_spo2  = false;
static bool s_f_temp  = false;
static bool s_f_bp    = false;
static bool s_f_batt  = false;

/* UI 更新定时器 (由 LVGL 主线程调用, 每秒检查缓冲) */
static void ui_update_timer(lv_timer_t*)
{
    int hr = 0, spo2 = 0, batt = -1, bp_sys = 0, bp_dia = 0;
    float temp = 0;
    bool has_hr = false, has_spo2 = false, has_temp = false, has_bp = false, has_batt = false;

    {
        std::lock_guard<std::mutex> lk(s_mtx);
        hr     = s_p_hr;
        spo2   = s_p_spo2;
        batt   = s_p_batt;
        bp_sys = s_p_bp_sys;
        bp_dia = s_p_bp_dia;
        temp   = s_p_temp;
        has_hr   = s_f_hr;
        has_spo2 = s_f_spo2;
        has_temp = s_f_temp;
        has_bp   = s_f_bp;
        has_batt = s_f_batt;
        s_f_hr = s_f_spo2 = s_f_temp = s_f_bp = s_f_batt = false;
    }

    char b[16];
    if (has_hr && s_val_hr) {
        snprintf(b,sizeof(b),"%d",hr); lv_label_set_text(s_val_hr,b);
        if (s_st_hr) set_status(s_st_hr, hr, 50, 120);
        if (s_chart_series) { lv_chart_set_next_value(s_chart,s_chart_series,hr); lv_chart_refresh(s_chart); }
    }
    if (has_spo2 && s_val_spo2) {
        snprintf(b,sizeof(b),"%d",spo2); lv_label_set_text(s_val_spo2,b);
        if (s_st_spo2) set_status(s_st_spo2, spo2, 90, 100);
    }
    if (has_temp && s_val_temp) {
        snprintf(b,sizeof(b),"%.1f",temp); lv_label_set_text(s_val_temp,b);
        if (s_st_temp) set_status(s_st_temp, (int)temp, 35, 38);
    }
    if (has_batt && s_batt_pct) {
        snprintf(b,sizeof(b),"%d%%",batt); lv_label_set_text(s_batt_pct,b);
        if (s_batt_fill) { int fw=(44-4)*batt/100; if(fw<0)fw=0; lv_obj_set_width(s_batt_fill,fw);
            lv_color_t fc = batt>60?C_GREEN:batt>20?C_ORANGE:C_RED; lv_obj_set_style_bg_color(s_batt_fill,fc,0); }
    }
    if (has_bp) {
        if (s_val_bps) { snprintf(b,sizeof(b),"%d",bp_sys); lv_label_set_text(s_val_bps,b); }
        if (s_val_bpd) { snprintf(b,sizeof(b),"%d",bp_dia); lv_label_set_text(s_val_bpd,b); }
        if (s_bp_st)   { lv_label_set_text(s_bp_st,"测量完成"); lv_obj_set_style_text_color(s_bp_st,C_GREEN,0); }
    }

}


/* 电池中值采集 (声明在 parse 之前) */
static int s_bs[3], s_bi=0; static lv_timer_t* s_bt=nullptr;

/* ========== BLE 数据解析 (在 BLE 线程调用, 仅写入缓冲) ========== */
/* 安全 trim: 去头尾空格 */
static char* trim(char* s) {
    while (*s == ' ') s++;
    char* end = s + strlen(s) - 1;
    while (end > s && *end == ' ') { *end = '\0'; end--; }
    return s;
}

static void parse_ble_data(const char* data)
{
    if (!data || !*data) return;

    char buf[256];
    strncpy(buf, data, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    int hr = 0, spo2 = 0, batt = -1, bp_sys = 0, bp_dia = 0;
    float temp = 0;
    bool got_hr = false, got_spo2 = false, got_temp = false;
    bool got_batt = false, got_bp = false;

    /* 按逗号拆分成 KEY=VALUE 或 KEY:VALUE */
    char* saveptr = nullptr;
    char* token = strtok_r(buf, ",", &saveptr);
    while (token)
    {
        token = trim(token);

        /* 找分隔符 (= 或 :) */
        char* sep = strchr(token, '=');
        if (!sep) sep = strchr(token, ':');
        if (sep) {
            *sep = '\0';
            char* key = trim(token);
            char* val = trim(sep + 1);

            /* ── 已知 KEY 映射 ── */
            if      (strcasecmp(key, "HR")    == 0) { hr = atoi(val);   if (hr > 0)   got_hr   = true; }
            else if (strcasecmp(key, "SPO2")  == 0) { spo2 = atoi(val); if (spo2 > 0) got_spo2 = true; }
            else if (strcasecmp(key, "TEMP")  == 0) { temp = atof(val); if (temp > 0) got_temp = true; }
            else if (strcasecmp(key, "BATT")  == 0) {
                batt = atoi(val);
                if (batt >= 1 && batt <= 100) got_batt = true; /* 丢弃 0 */
            }
            else if (strcasecmp(key, "BP")    == 0) {
                if (sscanf(val, "%d/%d", &bp_sys, &bp_dia) == 2 ||
                    sscanf(val, "%d,%d", &bp_sys, &bp_dia) == 2)
                    if (bp_sys > 0) got_bp = true;
            }
        }
        token = strtok_r(nullptr, ",", &saveptr);
    }

    /* 写入缓冲 (一次加锁) */
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        if (got_hr)   { s_p_hr = hr;       s_f_hr   = true; }
        if (got_spo2) { s_p_spo2 = spo2;   s_f_spo2 = true; }
        if (got_temp) { s_p_temp = temp;   s_f_temp = true; }
        if (got_batt) {
            if (s_bt && s_bi > 0 && s_bi <= 3)
                s_bs[s_bi - 1] = batt;
            else { s_p_batt = batt; s_f_batt = true; }
        }
        if (got_bp)   { s_p_bp_sys = bp_sys; s_p_bp_dia = bp_dia; s_f_bp = true; }
    }
}

/* ========== 辅助 ========== */
static lv_obj_t* mk_label(lv_obj_t* p, const char* t, int x, int y, const lv_font_t* f, lv_color_t c) {
    lv_obj_t* l = lv_label_create(p); lv_label_set_text(l, t); lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_color(l, c, 0); if (f) lv_obj_set_style_text_font(l, f, 0); return l;
}
static lv_obj_t* mk_card(lv_obj_t* p, int x, int y, int w, int h) {
    lv_obj_t* c = lv_obj_create(p); lv_obj_set_pos(c, x, y); lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, C_CARD, 0); lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_width(c, 1, 0); lv_obj_set_style_border_color(c, C_CARD_BORDER, 0);
    lv_obj_set_style_pad_all(c, 0, 0); lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE); return c;
}
static lv_obj_t* mk_btn(lv_obj_t* p, const char* t, int x, int y, int w, int h, lv_color_t bg, lv_event_cb_t cb) {
    lv_obj_t* b = lv_button_create(p); lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, bg, 0); lv_obj_set_style_radius(b, 6, 0);
    lv_obj_t* l = lv_label_create(b); lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, &ui_font_Font1, 0); lv_obj_set_style_text_color(l, C_TEXT, 0); lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr); return b;
}

/* 前向声明 */
static void set_btn_state(lv_obj_t* btn, bool enabled);

/* ========== 回调 ========== */
static void on_back(lv_event_t*){
    /* 关闭所有功能 */
    if (g_health_cb_stop_collect) g_health_cb_stop_collect();
    if (g_health_cb_stop_bp)      g_health_cb_stop_bp();
    if (s_bt) { lv_timer_del(s_bt); s_bt = nullptr; s_bi = 0; }
    s_coll_state = s_bp_state = CMD_IDLE;
    lv_screen_load(ui_Screen1);
}
static void on_start(lv_event_t*){
    if (s_coll_state == CMD_IDLE && g_health_cb_start_collect) {
        s_coll_state = CMD_WAITING;
        set_btn_state(s_btn_start, false);
        if(s_lbl_collecting){ lv_label_set_text(s_lbl_collecting,"等待应答..."); lv_obj_set_style_text_color(s_lbl_collecting,C_ORANGE,0); }
        g_health_cb_start_collect();
    }
}
static void on_stop(lv_event_t*){
    if (s_coll_state == CMD_ACTIVE && g_health_cb_stop_collect) {
        s_coll_state = CMD_WAITING;
        set_btn_state(s_btn_stop, false);
        if(s_lbl_collecting){ lv_label_set_text(s_lbl_collecting,"停止中..."); lv_obj_set_style_text_color(s_lbl_collecting,C_ORANGE,0); }
        g_health_cb_stop_collect();
    }
}
static void on_bp(lv_event_t*){
    if (s_bp_state == CMD_IDLE && g_health_cb_bp_measure) {
        s_bp_state = CMD_WAITING;
        set_btn_state(s_btn_bp, false);
        if(s_bp_st){ lv_label_set_text(s_bp_st,"等待应答..."); lv_obj_set_style_text_color(s_bp_st,C_ORANGE,0); }
        g_health_cb_bp_measure();
    }
}
static void on_bp_stop(lv_event_t*){
    if (s_bp_state == CMD_ACTIVE && g_health_cb_stop_bp) {
        s_bp_state = CMD_WAITING;
        set_btn_state(s_btn_bp_stop, false);
        if(s_bp_st){ lv_label_set_text(s_bp_st,"停止中..."); lv_obj_set_style_text_color(s_bp_st,C_ORANGE,0); }
        g_health_cb_stop_bp();
    }
}

static void batt_step(lv_timer_t* t){
    if(s_bi < 3){
        if(g_health_cb_batt_query) g_health_cb_batt_query();
        s_bi++;
    } else {
        /* 过滤掉 0 值, 取中值 */
        int vals[3], n = 0;
        for (int i = 0; i < 3; i++) if (s_bs[i] > 0) vals[n++] = s_bs[i];
        if (n >= 2) {
            /* 排序取中值 */
            if (vals[0] > vals[1]) { int t = vals[0]; vals[0] = vals[1]; vals[1] = t; }
            if (vals[1] > vals[2]) { int t = vals[1]; vals[1] = vals[2]; vals[2] = t; }
            if (vals[0] > vals[1]) { int t = vals[0]; vals[0] = vals[1]; vals[1] = t; }
            int m = vals[1];
            { std::lock_guard<std::mutex> lk(s_mtx); s_p_batt = m; s_f_batt = true; }
            lv_timer_del(t); s_bt = nullptr;
        } else if (n == 1) {
            { std::lock_guard<std::mutex> lk(s_mtx); s_p_batt = vals[0]; s_f_batt = true; }
            lv_timer_del(t); s_bt = nullptr;
        } else {
            /* 全是 0, 重置重试 */
            s_bi = 0; memset(s_bs, 0, sizeof(s_bs));
        }
    }
}

/* ========== 应答 & 按钮状态 ========== */
static void set_btn_state(lv_obj_t* btn, bool enabled)
{
    if (!btn) return;
    if (enabled) {
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    } else {
        lv_obj_add_state(btn, LV_STATE_DISABLED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_50, 0);
    }
}

/* 应答数据 (BLE线程写入, UI线程读取) */
static volatile uint16_t s_resp_code = 0;

void health_screen_on_resp(uint16_t code)
{
    s_resp_code = code;
    lv_async_call([](void*){
        uint16_t c = s_resp_code; s_resp_code = 0;
        switch (c) {
        /* ── 采集应答 ── */
        case 0xAB01:
            s_coll_state = CMD_ACTIVE;
            set_btn_state(s_btn_start, false);
            set_btn_state(s_btn_stop, true);
            if (s_lbl_collecting) { lv_label_set_text(s_lbl_collecting, "正在采集");
                lv_obj_set_style_text_color(s_lbl_collecting, C_GREEN, 0); }
            break;
        case 0xAB02:
            s_coll_state = CMD_IDLE;
            set_btn_state(s_btn_start, true);
            set_btn_state(s_btn_stop, false);
            if (s_lbl_collecting) { lv_label_set_text(s_lbl_collecting, "");
                lv_obj_set_style_text_color(s_lbl_collecting, C_DIM, 0); }
            break;
        case 0xAB06:
            s_bp_state = CMD_IDLE;
            set_btn_state(s_btn_bp, true);
            set_btn_state(s_btn_bp_stop, false);
            if (s_bp_st) { lv_label_set_text(s_bp_st, "测量已停止");
                lv_obj_set_style_text_color(s_bp_st, C_DIM, 0); }
            break;

        /* ── 血压应答 & 状态 ── */
        case 0xAB04:
            s_bp_state = CMD_ACTIVE;
            set_btn_state(s_btn_bp, false);
            set_btn_state(s_btn_bp_stop, true);
            if (s_bp_st) { lv_label_set_text(s_bp_st, "泄气调零中...");
                lv_obj_set_style_text_color(s_bp_st, C_ORANGE, 0); }
            break;
        case 0xAB14:
            if (s_bp_st) { lv_label_set_text(s_bp_st, "泄气调零中...");
                lv_obj_set_style_text_color(s_bp_st, C_ORANGE, 0); }
            break;
        case 0xAB24:
            if (s_bp_st) { lv_label_set_text(s_bp_st, "充气中...");
                lv_obj_set_style_text_color(s_bp_st, C_ORANGE, 0); }
            break;
        case 0xAB34:
            if (s_bp_st) { lv_label_set_text(s_bp_st, "泄气测量中...");
                lv_obj_set_style_text_color(s_bp_st, C_ORANGE, 0); }
            break;
        case 0xAB44:
            s_bp_state = CMD_IDLE;
            set_btn_state(s_btn_bp, true);
            set_btn_state(s_btn_bp_stop, false);
            if (s_bp_st) { lv_label_set_text(s_bp_st, "测量完成");
                lv_obj_set_style_text_color(s_bp_st, C_GREEN, 0); }
            break;
        }
    }, nullptr);
}

/* ========== 创建界面 ========== */
lv_obj_t* health_screen_create(void)
{
    s_screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_screen, C_BG, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* ── 顶栏 ── */
    lv_obj_t* top = lv_obj_create(s_screen);
    lv_obj_set_size(top, W, 50); lv_obj_set_pos(top, 0, 0);
    lv_obj_set_style_bg_color(top, C_CARD, 0); lv_obj_set_style_radius(top, 0, 0);
    lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    mk_btn(top, "< 返回", 12, 8, 70, 34, C_ACCENT, on_back);
    lv_obj_t* ttl = mk_label(top, "健康监测", 0, 0, &ui_font_Font1, C_TEXT);
    lv_obj_align(ttl, LV_ALIGN_CENTER, 0, 0);

    /* BLE 状态 (顶栏右侧, 电池左边) */
    s_ble_dot = lv_obj_create(top); lv_obj_set_pos(s_ble_dot, W-300, 20); lv_obj_set_size(s_ble_dot, 10, 10);
    lv_obj_set_style_bg_color(s_ble_dot, C_RED, 0); lv_obj_set_style_radius(s_ble_dot, 5, 0);
    lv_obj_set_style_border_width(s_ble_dot, 0, 0); lv_obj_set_style_pad_all(s_ble_dot, 0, 0);
    lv_obj_remove_flag(s_ble_dot, LV_OBJ_FLAG_SCROLLABLE);
    s_ble_lbl = mk_label(top, "BLE 未连接", W-286, 14, &ui_font_Font1, C_DIM);

    /* 电池 */
    lv_obj_t* bb = lv_obj_create(top); lv_obj_set_pos(bb, W-130, 10); lv_obj_set_size(bb, 44, 22);
    lv_obj_set_style_bg_opa(bb, LV_OPA_20, 0); lv_obj_set_style_bg_color(bb, C_TEXT, 0);
    lv_obj_set_style_border_width(bb, 2, 0); lv_obj_set_style_border_color(bb, C_TEXT, 0);
    lv_obj_set_style_radius(bb, 4, 0); lv_obj_set_style_pad_all(bb, 0, 0); lv_obj_remove_flag(bb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* bt = lv_obj_create(top); lv_obj_set_pos(bt, W-130+46, 15); lv_obj_set_size(bt, 6, 12);
    lv_obj_set_style_bg_color(bt, C_TEXT, 0); lv_obj_set_style_radius(bt, 2, 0); lv_obj_set_style_pad_all(bt, 0, 0);
    lv_obj_remove_flag(bt, LV_OBJ_FLAG_SCROLLABLE);
    s_batt_fill = lv_obj_create(top); lv_obj_set_pos(s_batt_fill, W-130+2, 12); lv_obj_set_size(s_batt_fill, 0, 18);
    lv_obj_set_style_bg_color(s_batt_fill, C_GREEN, 0); lv_obj_set_style_radius(s_batt_fill, 2, 0);
    lv_obj_set_style_pad_all(s_batt_fill, 0, 0); lv_obj_remove_flag(s_batt_fill, LV_OBJ_FLAG_SCROLLABLE);
    s_batt_pct = mk_label(top, "--%", W-70, 12, &ui_font_Font1, C_TEXT);

    /* ── 指标卡片行 ── */
    lv_obj_t* c1 = mk_card(s_screen, 14, 60, 155, 155);
    lv_obj_t* ic1 = lv_image_create(c1); lv_image_set_src(ic1, "A:assets/icon_heart.png");
    lv_obj_set_pos(ic1, 12, 12); lv_obj_set_size(ic1, 32, 32);
    mk_label(c1, "心率", 46, 14, &ui_font_Font1, C_DIM);
    s_val_hr = mk_label(c1, "--", 0, 38, &ui_font_Font30, C_TEXT); lv_obj_align(s_val_hr, LV_ALIGN_CENTER, 0, -4);
    mk_label(c1, "bpm", 0, 78, &ui_font_Font1, C_DIM); lv_obj_align(lv_obj_get_child(c1, lv_obj_get_child_cnt(c1) - 1), LV_ALIGN_CENTER, 0, 16);
    s_st_hr = mk_label(c1, "--", 0, 0, &ui_font_Font1, C_DIM); lv_obj_align(s_st_hr, LV_ALIGN_BOTTOM_MID, 0, -12);

    lv_obj_t* c2 = mk_card(s_screen, 182, 60, 155, 155);
    lv_obj_t* ic2 = lv_image_create(c2); lv_image_set_src(ic2, "A:assets/icon_spo2.png");
    lv_obj_set_pos(ic2, 12, 12); lv_obj_set_size(ic2, 32, 32);
    mk_label(c2, "血氧", 46, 14, &ui_font_Font1, C_DIM);
    s_val_spo2 = mk_label(c2, "--", 0, 38, &ui_font_Font30, C_TEXT); lv_obj_align(s_val_spo2, LV_ALIGN_CENTER, 0, -4);
    mk_label(c2, "%", 0, 78, &ui_font_Font1, C_DIM); lv_obj_align(lv_obj_get_child(c2, lv_obj_get_child_cnt(c2) - 1), LV_ALIGN_CENTER, 0, 16);
    s_st_spo2 = mk_label(c2, "--", 0, 0, &ui_font_Font1, C_DIM); lv_obj_align(s_st_spo2, LV_ALIGN_BOTTOM_MID, 0, -12);

    lv_obj_t* c3 = mk_card(s_screen, 350, 60, 155, 155);
    lv_obj_t* ic3 = lv_image_create(c3); lv_image_set_src(ic3, "A:assets/icon_temp.png");
    lv_obj_set_pos(ic3, 12, 12); lv_obj_set_size(ic3, 32, 32);
    mk_label(c3, "体温", 46, 14, &ui_font_Font1, C_DIM);
    s_val_temp = mk_label(c3, "--", 0, 38, &ui_font_Font30, C_TEXT); lv_obj_align(s_val_temp, LV_ALIGN_CENTER, 0, -4);
    mk_label(c3, "摄氏度", 0, 78, &ui_font_Font1, C_DIM); lv_obj_align(lv_obj_get_child(c3, lv_obj_get_child_cnt(c3) - 1), LV_ALIGN_CENTER, 0, 16);
    s_st_temp = mk_label(c3, "--", 0, 0, &ui_font_Font1, C_DIM); lv_obj_align(s_st_temp, LV_ALIGN_BOTTOM_MID, 0, -12);

    /* ── 心率图表 ── */
    lv_obj_t* cc = mk_card(s_screen, 14, 226, 498, 274);
    mk_label(cc, "心率趋势", 14, 8, &ui_font_Font1, C_DIM);
    s_chart = lv_chart_create(cc);
    lv_obj_set_pos(s_chart, 6, 30); lv_obj_set_size(s_chart, 486, 208);
    lv_obj_set_style_bg_opa(s_chart, LV_OPA_20, 0); lv_obj_set_style_bg_color(s_chart, C_BG, 0);
    lv_obj_set_style_radius(s_chart, 8, 0); lv_obj_set_style_pad_all(s_chart, 8, 0);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE); lv_chart_set_point_count(s_chart, CHART_PTS);
    lv_chart_set_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 40, 160); lv_chart_set_div_line_count(s_chart, 4, 0);
    s_chart_series = lv_chart_add_series(s_chart, C_CHART_LINE, LV_CHART_AXIS_PRIMARY_Y);

    /* ── 采集按钮 (图表下方居中) ── */
    s_btn_start = mk_btn(s_screen, "开始采集", 14, 510, 110, 34, C_GREEN, on_start);
    s_btn_stop  = mk_btn(s_screen, "停止采集", 134, 510, 110, 34, C_RED, on_stop);
    set_btn_state(s_btn_stop, false);
    s_lbl_collecting = mk_label(s_screen, "", 260, 518, &ui_font_Font1, C_DIM);

    /* ── 血压卡片(占满右侧) ── */
    lv_obj_t* bp = mk_card(s_screen, 526, 60, 484, 430);
    lv_obj_t* ic4 = lv_image_create(bp); lv_image_set_src(ic4, "A:assets/icon_bp.png");
    lv_obj_set_pos(ic4, 12, 12); lv_obj_set_size(ic4, 32, 32);
    mk_label(bp, "血压", 46, 14, &ui_font_Font1, C_DIM);

    /* 血压按钮 (卡片下方居中) */
    s_btn_bp      = mk_btn(bp, "血压测量", 40, 370, 120, 38, C_ACCENT, on_bp);
    s_btn_bp_stop = mk_btn(bp, "停止测量", 180, 370, 120, 38, C_RED, on_bp_stop);
    set_btn_state(s_btn_bp_stop, false);

    /* 收缩压 (大字) */
    mk_label(bp, "收缩压", 30, 60, &ui_font_Font1, C_DIM);
    s_val_bps = mk_label(bp, "--", 30, 90, &ui_font_Font30, C_TEXT);
    mk_label(bp, "mmHg", 160, 100, &ui_font_Font1, C_DIM);

    /* 舒张压 (大字) */
    mk_label(bp, "舒张压", 30, 170, &ui_font_Font1, C_DIM);
    s_val_bpd = mk_label(bp, "--", 30, 200, &ui_font_Font30, C_TEXT);
    mk_label(bp, "mmHg", 160, 210, &ui_font_Font1, C_DIM);

    /* 状态 */
    s_bp_st = mk_label(bp, "", 30, 280, &ui_font_Font1, C_DIM);
    mk_label(bp, "测量前请佩戴袖带\n保持静止不动", 30, 310, &ui_font_Font1, C_DIM);

    lv_timer_create(ui_update_timer, 500, nullptr);
    printf("[Health] screen created\n");
    return s_screen;
}


void health_screen_show(void)
{
    if (!s_screen) {
        s_screen = health_screen_create();
    }
    /* 重置所有数据显示为"--" */
    if (s_val_hr)     lv_label_set_text(s_val_hr, "--");
    if (s_val_spo2)   lv_label_set_text(s_val_spo2, "--");
    if (s_val_temp)   lv_label_set_text(s_val_temp, "--");
    if (s_val_bps)    lv_label_set_text(s_val_bps, "--");
    if (s_val_bpd)    lv_label_set_text(s_val_bpd, "--");
    if (s_bp_st)      { lv_label_set_text(s_bp_st, "");
                        lv_obj_set_style_text_color(s_bp_st, C_DIM, 0); }
    if (s_st_hr)      lv_label_set_text(s_st_hr, "--");
    if (s_st_spo2)    lv_label_set_text(s_st_spo2, "--");
    if (s_st_temp)    lv_label_set_text(s_st_temp, "--");
    if (s_batt_pct)   lv_label_set_text(s_batt_pct, "--%");
    if (s_batt_fill)  lv_obj_set_width(s_batt_fill, 0);
    if (s_chart_series) lv_chart_set_all_value(s_chart, s_chart_series, 0);
    if (s_lbl_collecting) { lv_label_set_text(s_lbl_collecting, "");
        lv_obj_set_style_text_color(s_lbl_collecting, C_DIM, 0); }
    /* 重置采集/血压状态 */
    s_coll_state = s_bp_state = CMD_IDLE;
    set_btn_state(s_btn_start, true);
    set_btn_state(s_btn_stop, false);
    set_btn_state(s_btn_bp, true);
    set_btn_state(s_btn_bp_stop, false);
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_f_hr = s_f_spo2 = s_f_temp = s_f_bp = s_f_batt = false;
        s_p_hr = s_p_spo2 = s_p_bp_sys = s_p_bp_dia = 0;
        s_p_temp = 0;
    }

    lv_screen_load(s_screen);

    /* 进入界面时查询当前 BLE 状态 */
    if (g_health_cb_is_ble_ok) health_screen_on_ble_state(g_health_cb_is_ble_ok());
}

void health_screen_on_data(const char* data)
{
    parse_ble_data(data);  /* 线程安全: 仅写缓冲, 不直接操作 LVGL */
}

void health_screen_on_ble_state(bool ok)
{
    s_ble_ok = ok;
    lv_async_call([](void*){
        if (s_ble_dot) lv_obj_set_style_bg_color(s_ble_dot, s_ble_ok ? C_GREEN : C_RED, 0);
        if (s_ble_lbl) { lv_label_set_text(s_ble_lbl, s_ble_ok ? "BLE 已连接" : "BLE 未连接");
            lv_obj_set_style_text_color(s_ble_lbl, s_ble_ok ? C_GREEN : C_DIM, 0); }
    }, nullptr);
}

void health_screen_set_battery(int percent)
{
    s_p_batt = percent;
    s_f_batt = true;
}

void health_screen_create_entry_btn(void)
{
    lv_obj_t* btn = lv_imagebutton_create(ui_Screen1);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/health_icon.png", NULL);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, "A:assets/health_icon.png", NULL);
    lv_obj_set_size(btn, 64, 64);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_set_x(btn, 232); lv_obj_set_y(btn, 62);
    lv_obj_set_align(btn, LV_ALIGN_CENTER);
    lv_obj_add_event_cb(btn, [](lv_event_t*){ UI_OPEN_Health(); }, LV_EVENT_CLICKED, NULL);
}
