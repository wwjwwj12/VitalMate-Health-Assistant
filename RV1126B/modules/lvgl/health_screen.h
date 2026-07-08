#ifndef _HEALTH_SCREEN_H_
#define _HEALTH_SCREEN_H_

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* BLE 操作回调 (由上层 lvgl_thread.cc 设置, 避免模块依赖) */
typedef void (*health_ble_cmd_cb)(void);

extern health_ble_cmd_cb g_health_cb_start_collect;
extern health_ble_cmd_cb g_health_cb_stop_collect;
extern health_ble_cmd_cb g_health_cb_bp_measure;
extern health_ble_cmd_cb g_health_cb_batt_query;
extern health_ble_cmd_cb g_health_cb_stop_bp;

/* 查询当前 BLE 是否就绪 (由 lvgl_thread.cc 设置) */
typedef bool (*health_ble_state_cb)(void);
extern health_ble_state_cb g_health_cb_is_ble_ok;

/* BLE 应答回调 (C 接口, 供 lvgl_thread.cc 注册到 BleHealthClient) */
void health_screen_on_resp(uint16_t code);

lv_obj_t* health_screen_create(void);
void health_screen_show(void);
void health_screen_create_entry_btn(void);  /* 在 Screen1 创建入口图标 */
void health_screen_on_data(const char* data);
void health_screen_on_ble_state(bool connected);
void health_screen_set_battery(int percent);

#ifdef __cplusplus
}
#endif

#endif
