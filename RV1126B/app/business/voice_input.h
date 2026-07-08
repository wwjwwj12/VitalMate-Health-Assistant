#ifndef _VOICE_INPUT_H_
#define _VOICE_INPUT_H_

#include "lvgl.h"

/* 语音输入按钮 (屏幕底部中间)
   图片: A:assets/voice_input.png
   长按 → 录音 → 松开 → Whisper 转文本 → 串口输出 */

lv_obj_t* voice_input_create_entry_btn(void);
void voice_input_hide_btn(void);
void voice_input_show_btn(void);

#endif
