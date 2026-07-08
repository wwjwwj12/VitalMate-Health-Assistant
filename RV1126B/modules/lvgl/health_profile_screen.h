#ifndef _HEALTH_PROFILE_SCREEN_H_
#define _HEALTH_PROFILE_SCREEN_H_

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t* health_profile_screen_create(void);
void health_profile_screen_show(void);
void health_profile_screen_create_entry_btn(void);

#ifdef __cplusplus
}
#endif

#endif
