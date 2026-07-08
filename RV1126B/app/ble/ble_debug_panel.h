/*
 * ble_debug_panel.h — BLE 调试面板 (临时, 后续删除)
 *
 * 在屏幕上放置一个浮动按钮, 点击展开命令列表:
 *   - 开始采集 / 停止采集
 *   - 单次环境温度
 *   - 血压测量
 *   - 电池电压
 *   - 显示连接状态
 */

#ifndef BLE_DEBUG_PANEL_H
#define BLE_DEBUG_PANEL_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 在主屏幕上创建 BLE 调试按钮和命令面板
 *
 * 调用时机: lvgl_demo_init() 后调用一次。
 * 删除: 后续不需要时, 删除此文件和调用点即可。
 */
void ble_debug_panel_create(void);

/**
 * @brief 销毁调试面板
 */
void ble_debug_panel_destroy(void);

#ifdef __cplusplus
}
#endif

#endif /* BLE_DEBUG_PANEL_H */
