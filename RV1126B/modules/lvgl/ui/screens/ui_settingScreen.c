#include "../ui.h"

/* ── 外部字体(运行时加载) ── */
extern lv_font_t* g_noto_20;
static inline const lv_font_t* fnt() { return g_noto_20 ? g_noto_20 : &ui_font_Font1; }

/* ── SquareLine 遗留变量 (外部引用, 保留) ── */
lv_obj_t *ui_settingScreen   = NULL;
lv_obj_t *ui_drinksetPanel   = NULL;
lv_obj_t *ui_Label12         = NULL;
lv_obj_t *ui_Label15         = NULL;
lv_obj_t *ui_intervalminutes = NULL;
lv_obj_t *ui_Label13         = NULL;
lv_obj_t *ui_drinkSwitch     = NULL;
lv_obj_t *ui_Button5         = NULL;
lv_obj_t *ui_Label16         = NULL;

/* ── 全局控件 (供 lvgl_thread.cc 设置回调) ── */
lv_obj_t *g_set_drink_switch   = NULL;
lv_obj_t *g_set_drink_interval = NULL;
lv_obj_t *g_set_sed_switch     = NULL;
lv_obj_t *g_set_sed_interval   = NULL;

/* ============================================================================
 * 事件 (SquareLine 遗留)
 * ============================================================================ */
void ui_event_drinkSwitch(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *target = lv_event_get_target(e);
    if (code == LV_EVENT_VALUE_CHANGED && lv_obj_has_state(target, LV_STATE_CHECKED)) OPEN_Drinker(e);
    if (code == LV_EVENT_VALUE_CHANGED && !lv_obj_has_state(target, LV_STATE_CHECKED)) CLOSE_Drinker(e);
}

void ui_event_Button5(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_RELEASED)
        _ui_screen_change(&ui_Screen1, LV_SCR_LOAD_ANIM_FADE_ON, 500, 0, &ui_Screen1_screen_init);
}

/* ============================================================================
 * 辅助
 * ============================================================================ */
static lv_obj_t* mk_row(lv_obj_t* p) {
    lv_obj_t* r = lv_obj_create(p);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(r, 6, 0); lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}
static lv_obj_t* mk_lbl(lv_obj_t* p, const char* t, int w) {
    lv_obj_t* l = lv_label_create(p); lv_label_set_text(l, t); lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, fnt(), 0); lv_obj_set_style_text_color(l, lv_color_hex(0x475569), 0);
    return l;
}
static lv_obj_t* mk_sw(lv_obj_t* p) { lv_obj_t* s = lv_switch_create(p); lv_obj_set_size(s, 50, 25); return s; }
static lv_obj_t* mk_dd(lv_obj_t* p, const char* o, int w) {
    lv_obj_t* d = lv_dropdown_create(p); lv_dropdown_set_options(d, o); lv_obj_set_size(d, w, 30);
    lv_obj_set_style_text_font(d, &ui_font_Font1, LV_PART_MAIN);  /* 只文本, 不碰箭头 */
    lv_obj_set_style_text_font(lv_dropdown_get_list(d), &ui_font_Font1, 0);
    return d;
}
static lv_obj_t* mk_block(lv_obj_t* p, const char* title) {
    lv_obj_t* b = lv_obj_create(p); lv_obj_set_size(b, lv_pct(90), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xF0F4F8), 0); lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_radius(b, 10, 0); lv_obj_set_style_pad_all(b, 12, 0);
    lv_obj_set_style_margin_all(b, 8, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN); lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* tt = lv_label_create(b); lv_label_set_text(tt, title);
    lv_obj_set_style_text_font(tt, fnt(), 0); lv_obj_set_style_text_color(tt, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_margin_bottom(tt, 8, 0);
    return b;
}

/* ============================================================================
 * 初始化
 * ============================================================================ */
void ui_settingScreen_screen_init(void) {
    ui_settingScreen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui_settingScreen, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_all(ui_settingScreen, 0, 0);
    lv_obj_remove_flag(ui_settingScreen, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏 */
    lv_obj_t* top = lv_obj_create(ui_settingScreen);
    lv_obj_set_size(top, lv_pct(100), 44); lv_obj_set_style_bg_color(top, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_pad_all(top, 8, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    ui_Button5 = lv_button_create(top); lv_obj_set_size(ui_Button5, 64, 34);
    lv_obj_set_style_bg_color(ui_Button5, lv_color_hex(0x475569), 0); lv_obj_set_style_radius(ui_Button5, 6, 0);
    ui_Label16 = lv_label_create(ui_Button5); lv_label_set_text(ui_Label16, "< 返回"); lv_obj_center(ui_Label16);
    lv_obj_set_style_text_font(ui_Label16, fnt(), 0);
    lv_obj_add_event_cb(ui_Button5, ui_event_Button5, LV_EVENT_ALL, NULL);

    lv_obj_t* title = lv_label_create(top); lv_label_set_text(title, "功能设置");
    lv_obj_set_style_text_font(title, fnt(), 0); lv_obj_set_style_text_color(title, lv_color_hex(0xE0E8F0), 0);

    lv_obj_t* dum = lv_obj_create(top); lv_obj_set_size(dum, 64, 1);
    lv_obj_set_style_bg_opa(dum, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(dum, 0, 0);

    /* 可滚动区域 */
    lv_obj_t* scroll = lv_obj_create(ui_settingScreen);
    lv_obj_set_size(scroll, lv_pct(100), 600 - 44); lv_obj_set_pos(scroll, 0, 44);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(scroll, 0, 0);
    lv_obj_set_style_pad_all(scroll, 16, 0); lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(scroll, LV_OBJ_FLAG_SCROLLABLE);

    /* ════ 区块1: 提醒功能 ════ */
    {
        lv_obj_t* blk = mk_block(scroll, "提醒功能");

        /* ─ 喝水提醒 ─ */
        lv_obj_t* r = mk_row(blk);
        mk_lbl(r, "喝水提醒", 80); mk_lbl(r, "开关", 40);
        g_set_drink_switch = mk_sw(r); lv_obj_add_state(g_set_drink_switch, LV_STATE_CHECKED);
        lv_obj_set_style_margin_right(g_set_drink_switch, 20, 0);
        mk_lbl(r, "间隔", 40);
        g_set_drink_interval = mk_dd(r, "20分钟\n30分钟\n40分钟\n50分钟\n1小时\n1.5小时\n2小时\n2.5小时\n3小时", 160);
        /* 兼容旧 SquareLine 变量 */
        ui_drinkSwitch = g_set_drink_switch;
        ui_intervalminutes = (lv_obj_t*)g_set_drink_interval;
        lv_obj_add_event_cb(g_set_drink_switch, ui_event_drinkSwitch, LV_EVENT_ALL, NULL);

        /* ─ 久坐提醒 ─ */
        r = mk_row(blk);
        mk_lbl(r, "久坐提醒", 80); mk_lbl(r, "开关", 40);
        g_set_sed_switch = mk_sw(r); lv_obj_add_state(g_set_sed_switch, LV_STATE_CHECKED);
        lv_obj_set_style_margin_right(g_set_sed_switch, 20, 0);
        mk_lbl(r, "间隔", 40);
        g_set_sed_interval = mk_dd(r, "40分钟\n50分钟\n1小时\n1.5小时\n2小时\n3小时", 160);

        /* ─ 坐姿提醒 ─ */
        r = mk_row(blk);
        mk_lbl(r, "坐姿提醒", 80); mk_lbl(r, "开关", 40);
        lv_obj_t* pos_sw = mk_sw(r);
        lv_obj_set_style_margin_right(pos_sw, 20, 0);
        mk_lbl(r, "灵敏度", 60);
        lv_obj_t* pos_dd = mk_dd(r, "高\n中\n低", 120);
    }

    /* ════ 区块2: 多媒体 ════ */
    {
        lv_obj_t* blk = mk_block(scroll, "多媒体");

        lv_obj_t* r = mk_row(blk);
        mk_lbl(r, "静音", 80); lv_obj_t* mute = mk_sw(r);

        r = mk_row(blk);
        mk_lbl(r, "息屏间隔", 80);
        lv_obj_t* scr_dd = mk_dd(r, "30秒\n1分钟\n5分钟\n30分钟\n永不", 150);

        r = mk_row(blk);
        mk_lbl(r, "屏幕亮度", 80);
        lv_obj_t* brt = lv_slider_create(r); lv_obj_set_size(brt, 220, 10);
        lv_slider_set_range(brt, 0, 100); lv_slider_set_value(brt, 80, LV_ANIM_OFF);
    }

}

void ui_settingScreen_screen_destroy(void) {
    if (ui_settingScreen) lv_obj_del(ui_settingScreen);
    ui_settingScreen = NULL; ui_drinksetPanel = NULL; ui_Label12 = NULL; ui_Label15 = NULL;
    ui_intervalminutes = NULL; ui_Label13 = NULL; ui_drinkSwitch = NULL;
    ui_Button5 = NULL; ui_Label16 = NULL;
    g_set_sed_switch = NULL; g_set_sed_interval = NULL;
}
