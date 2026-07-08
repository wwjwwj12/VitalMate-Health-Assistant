/*
 * ble_debug_panel.cc — BLE 调试面板 (临时, 后续删除)
 *
 * 屏幕中央半透明面板, 直接显示所有命令按钮和连接状态。
 * 删除方式: 删除 ble_debug_panel.h/.cc, 移除 lvgl_thread.cc 中的调用。
 */

#include "ble_debug_panel.h"
#include "ble_health_client.h"
#include "lvgl/lvgl.h"
#include "lvgl_manager.h"   /* 为了 ui_font_Font1 (CJK 字体) */
#include <cstdio>

/* ============================================================================
 * 颜色
 * ============================================================================ */
#define COL_BG         lv_color_hex(0x2D2D2D)
#define COL_BTN        lv_color_hex(0x4A90D9)
#define COL_BTN_ACTIVE lv_color_hex(0xFF9500)
#define COL_TEXT        lv_color_hex(0xFFFFFF)
#define COL_GREEN       lv_color_hex(0x34C759)
#define COL_RED         lv_color_hex(0xFF3B30)

/* ============================================================================
 * 静态变量
 * ============================================================================ */

static lv_obj_t* s_panel       = nullptr;  /* 面板容器 */
static lv_obj_t* s_status_label = nullptr; /* 连接状态 */
static lv_timer_t* s_status_timer = nullptr;

/* ============================================================================
 * 命令按钮回调
 * ============================================================================ */

static void on_start_collect(lv_event_t* e)
{
    (void)e;
    printf("[BLE_DEBUG] → 开始采集\n");
    BleHealthClient::instance().cmd_start_collect();
}

static void on_stop_collect(lv_event_t* e)
{
    (void)e;
    printf("[BLE_DEBUG] → 停止采集\n");
    BleHealthClient::instance().cmd_stop_collect();
}

static void on_ambient_once(lv_event_t* e)
{
    (void)e;
    printf("[BLE_DEBUG] → 环境温度\n");
    BleHealthClient::instance().cmd_ambient_once();
}

static void on_bp_measure(lv_event_t* e)
{
    (void)e;
    printf("[BLE_DEBUG] → 血压测量\n");
    BleHealthClient::instance().cmd_bp_measure();
}

static void on_batt_voltage(lv_event_t* e)
{
    (void)e;
    printf("[BLE_DEBUG] → 电池电压\n");
    BleHealthClient::instance().cmd_batt_voltage();
}

/* ============================================================================
 * 创建按钮
 * ============================================================================ */

static lv_obj_t* make_btn(lv_obj_t* parent, const char* text,
                           int y, lv_event_cb_t cb)
{
    lv_obj_t* btn = lv_button_create(parent);
    lv_obj_set_size(btn, 170, 38);
    lv_obj_set_pos(btn, 15, y);
    lv_obj_set_style_bg_color(btn, COL_BTN, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(btn, COL_BTN_ACTIVE, LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 6, LV_STATE_DEFAULT);

    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, COL_TEXT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(label, &ui_font_Font1, LV_STATE_DEFAULT); /* CJK */
    lv_obj_center(label);

    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
    return btn;
}

/* ============================================================================
 * 状态刷新
 * ============================================================================ */

static void refresh_status(lv_timer_t* t)
{
    (void)t;
    if (!s_status_label) return;

    auto& ble = BleHealthClient::instance();
    switch (ble.state())
    {
    case BleState::IDLE:
        lv_label_set_text(s_status_label, "BLE: 未启动");
        lv_obj_set_style_text_color(s_status_label, COL_RED, LV_STATE_DEFAULT);
        break;
    case BleState::SCANNING:
        lv_label_set_text(s_status_label, "BLE: 扫描中...");
        lv_obj_set_style_text_color(s_status_label, COL_BTN, LV_STATE_DEFAULT);
        break;
    case BleState::CONNECTING:
        lv_label_set_text(s_status_label, "BLE: 连接中...");
        lv_obj_set_style_text_color(s_status_label, COL_BTN, LV_STATE_DEFAULT);
        break;
    case BleState::DISCOVERING:
        lv_label_set_text(s_status_label, "BLE: 发现服务...");
        lv_obj_set_style_text_color(s_status_label, COL_BTN, LV_STATE_DEFAULT);
        break;
    case BleState::READY:
        lv_label_set_text(s_status_label, "BLE: OK 已连接");
        lv_obj_set_style_text_color(s_status_label, COL_GREEN, LV_STATE_DEFAULT);
        break;
    case BleState::DISCONNECTED:
        lv_label_set_text(s_status_label, "BLE: -- 断连");
        lv_obj_set_style_text_color(s_status_label, COL_RED, LV_STATE_DEFAULT);
        break;
    }
}

/* ============================================================================
 * 创建面板
 * ============================================================================ */

void ble_debug_panel_create(void)
{
    lv_obj_t* screen = lv_screen_active();
    if (!screen) return;

    /* ── 面板: 屏幕中央 ── */
    s_panel = lv_obj_create(screen);
    lv_obj_set_size(s_panel, 200, 280);
    lv_obj_center(s_panel);
    lv_obj_set_style_bg_color(s_panel, COL_BG, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_80, LV_STATE_DEFAULT);
    lv_obj_set_style_radius(s_panel, 8, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(s_panel, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(s_panel, COL_BTN, LV_STATE_DEFAULT);
    lv_obj_set_style_pad_all(s_panel, 0, LV_STATE_DEFAULT);

    /* ── 标题 ── */
    lv_obj_t* title = lv_label_create(s_panel);
    lv_label_set_text(title, "BLE 调试");
    lv_obj_set_style_text_color(title, COL_TEXT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(title, &ui_font_Font1, LV_STATE_DEFAULT);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);

    /* ── 状态 ── */
    s_status_label = lv_label_create(s_panel);
    lv_label_set_text(s_status_label, "BLE: --");
    lv_obj_set_style_text_color(s_status_label, COL_RED, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(s_status_label, &ui_font_Font1, LV_STATE_DEFAULT);
    lv_obj_align(s_status_label, LV_ALIGN_TOP_MID, 0, 30);

    /* ── 命令按钮 ── */
    int y0 = 58, dy = 44;
    make_btn(s_panel, "开始采集",    y0,         on_start_collect);
    make_btn(s_panel, "停止采集",    y0 + dy,     on_stop_collect);
    make_btn(s_panel, "环境温度",    y0 + dy*2,   on_ambient_once);
    make_btn(s_panel, "血压测量",    y0 + dy*3,   on_bp_measure);
    make_btn(s_panel, "电池电压",    y0 + dy*4,   on_batt_voltage);

    /* ── 状态刷新定时器 ── */
    s_status_timer = lv_timer_create(refresh_status, 1000, nullptr);

    printf("[BLE_DEBUG] 调试面板已创建 (屏幕中央)\n");
}

void ble_debug_panel_destroy(void)
{
    if (s_status_timer) { lv_timer_delete(s_status_timer); s_status_timer = nullptr; }
    if (s_panel)        { lv_obj_delete(s_panel); s_panel = nullptr; }
    s_status_label = nullptr;
}
