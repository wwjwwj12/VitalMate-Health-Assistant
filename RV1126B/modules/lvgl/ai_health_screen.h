#ifndef _AI_HEALTH_SCREEN_H_
#define _AI_HEALTH_SCREEN_H_

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── 回调 (隐藏/显示日常对话图标) ── */
typedef void (*ai_health_ui_cb)(void);
extern ai_health_ui_cb g_ai_health_on_enter;   // 进入时隐藏闲聊图标
extern ai_health_ui_cb g_ai_health_on_leave;   // 离开时恢复

/* ── 回调 (由 lvgl_thread.cc 设置) ── */

/* 语音识别: 传入PCM音频, 异步回调返回文本 */
typedef void (*ai_health_asr_cb)(const float* pcm, int samples, int rate,
                                  void (*callback)(void* ctx, const char* text), void* ctx);
extern ai_health_asr_cb g_ai_health_asr;

/* LLM 对话: 传入用户文本+历史摘要, 异步回调返回AI回复+更新摘要 */
typedef void (*ai_health_llm_cb)(const char* user_text, const char* summary_in,
                                  void (*callback)(void* ctx, const char* reply, const char* summary_out),
                                  void* ctx);
extern ai_health_llm_cb g_ai_health_llm;

/* ── 公开接口 ── */
lv_obj_t* ai_health_screen_create(void);
void ai_health_screen_show(void);
void ai_health_screen_create_entry_btn(void);

#ifdef __cplusplus
}
#endif

#endif
