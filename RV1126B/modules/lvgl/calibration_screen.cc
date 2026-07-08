#include "calibration_screen.h"
#include "ui.h"
#include "ui_passing.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <ctime>
#include <vector>

calib_frame_cb  g_calib_frame_cb  = nullptr;
calib_active_cb g_calib_active_cb = nullptr;
calib_ctrl_cb   g_calib_ctrl_cb   = nullptr;
calib_pose_cb   g_calib_pose_cb   = nullptr;
calib_save_cb   g_calib_save_cb   = nullptr;

/* 颜色 */
#define C_BG    lv_color_hex(0x0D1B2A)
#define C_GREEN lv_color_hex(0x22C55E)
#define C_BLUE  lv_color_hex(0x3B82F6)
#define C_TEXT  lv_color_hex(0xE0E8F0)

static lv_obj_t* s_screen   = nullptr;
static lv_obj_t* s_preview  = nullptr;
static lv_obj_t* s_lbl_stat = nullptr;
static lv_obj_t* s_lbl_cnt  = nullptr;
static lv_timer_t* s_prev_timer = nullptr;
static lv_timer_t* s_cal_timer  = nullptr;

static std::vector<uint8_t> s_img_buf;
static lv_image_dsc_t s_img_dsc;

/* 校准状态机 */
enum { CS_IDLE, CS_COUNTDOWN, CS_COLLECTING, CS_DONE };
static int  s_cs = CS_IDLE;
static int  s_countdown = 3, s_collect = 6;
static int  s_n;
static float s_sum_kp[5];
static int   s_sum_cx, s_sum_cy, s_sum_bw, s_sum_bh;

/* ========== 虚线框 ========== */
static lv_obj_t* mk_dash_box(lv_obj_t* p, int x, int y, int w, int h, int r) {
    lv_obj_t* o = lv_obj_create(p);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 3, 0);
    lv_obj_set_style_border_color(o, C_GREEN, 0);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* ========== 预览刷新 ========== */
static void prev_timer_cb(lv_timer_t*) {
    if (!g_calib_frame_cb || !s_preview) return;
    void* d = nullptr; int fw=0, fh=0;
    if (!g_calib_frame_cb(&d, &fw, &fh) || !d) return;
    size_t sz = fw*fh*3;
    if (s_img_buf.size() < sz) s_img_buf.resize(sz);
    memcpy(s_img_buf.data(), d, sz);
    s_img_dsc.header.cf = LV_COLOR_FORMAT_RGB888;
    s_img_dsc.header.w = fw; s_img_dsc.header.h = fh;
    s_img_dsc.data = s_img_buf.data(); s_img_dsc.data_size = sz;
    lv_image_set_src(s_preview, &s_img_dsc);
}

/* ========== 校准定时器 ========== */
static void calib_timer_cb(lv_timer_t* t) {
    if (s_cs == CS_COUNTDOWN) {
        s_countdown--;
        if (s_lbl_cnt) { char b[8]; snprintf(b,sizeof(b),"%d",s_countdown); lv_label_set_text(s_lbl_cnt,b); }
        if (s_countdown <= 0) {
            s_cs = CS_COLLECTING; s_collect = 6; s_n = 0;
            memset(s_sum_kp, 0, sizeof(s_sum_kp));
            s_sum_cx=s_sum_cy=s_sum_bw=s_sum_bh=0;
            if (s_lbl_stat) lv_label_set_text(s_lbl_stat, "采集中,请保持坐姿...");
            if (s_lbl_cnt) lv_label_set_text(s_lbl_cnt, "");
            if (g_calib_ctrl_cb) g_calib_ctrl_cb(true);
        }
    } else if (s_cs == CS_COLLECTING) {
        float kp[17][3]={}; int bb[4]={};
        if (g_calib_pose_cb && g_calib_pose_cb(kp, bb)) {
            int bw=bb[2]-bb[0], bh=bb[3]-bb[1];
            int cx=(bb[0]+bb[2])/2, cy=(bb[1]+bb[3])/2;
            float lsx=kp[5][0],lsy=kp[5][1],rsx=kp[6][0],rsy=kp[6][1];
            float sh=sqrtf((rsx-lsx)*(rsx-lsx)+(rsy-lsy)*(rsy-lsy));
            float msx=(lsx+rsx)*.5f, msy=(lsy+rsy)*.5f;
            s_sum_cx+=cx;s_sum_cy+=cy;s_sum_bw+=bw;s_sum_bh+=bh;
            s_sum_kp[0]+=(kp[0][1]-msy)/(bh+1.f);
            s_sum_kp[1]+=0;
            s_sum_kp[2]+=(kp[0][0]-msx)/(bw+1.f);
            s_sum_kp[3]+=(rsy-lsy)/(sh+1.f);
            s_sum_kp[4]+=sh;
            s_n++;
        }
        s_collect--;
        if (s_lbl_cnt) { char b[8]; snprintf(b,sizeof(b),"%d",s_collect); lv_label_set_text(s_lbl_cnt,b); }
        if (s_collect <= 0) {
            lv_timer_del(t); s_cal_timer=nullptr; s_cs=CS_DONE;
            if (g_calib_ctrl_cb) g_calib_ctrl_cb(false);
            if (s_n > 0) {
                uint8_t raw[128]; memset(raw,0,sizeof(raw));
                uint32_t* r=(uint32_t*)raw;
                /* PostureCalibData 内存布局 (ARM32, 有对齐填充):
                   off 0: magic(u32)  off 4: version(u32)  off 8: timestamp(i64,8B)
                   off16: valid(bool,1B)+pad(3B)
                   off20: cx(i32)  off24: cy(i32)  off28: w(i32)  off32: h(i32)
                   off36: head_r(f32)  off40: round_r  off44: face_a  off48: sh_a  off52: sh_w
                   int→[5]=cx [6]=cy [7]=w [8]=h
                   float→[9]=head_r [10]=round_r [11]=face_a [12]=sh_a [13]=sh_w */
                r[0]=0x504F5354; r[1]=1; r[2]=(uint32_t)time(nullptr); r[4]=1;  // r[4]=valid=true
                ((int*)r)[5]=s_sum_cx/s_n; ((int*)r)[6]=s_sum_cy/s_n;
                ((int*)r)[7]=s_sum_bw/s_n; ((int*)r)[8]=s_sum_bh/s_n;
                ((float*)r)[9] =s_sum_kp[0]/s_n; ((float*)r)[10]=s_sum_kp[1]/s_n;
                ((float*)r)[11]=s_sum_kp[2]/s_n; ((float*)r)[12]=s_sum_kp[3]/s_n;
                ((float*)r)[13]=s_sum_kp[4]/s_n;
                if (g_calib_save_cb) g_calib_save_cb(raw);
                if (s_lbl_stat) lv_label_set_text(s_lbl_stat, "校准完成!");
                printf("[校准] ====== 校准完成 ======\n");
                printf("[校准] 位置: cx=%d cy=%d w=%d h=%d\n",
                       s_sum_cx/s_n, s_sum_cy/s_n, s_sum_bw/s_n, s_sum_bh/s_n);
                printf("[校准] 姿态基线: head_r=%.3f round_r=%.3f face_a=%.3f sh_a=%.3f sh_w=%.0f\n",
                       s_sum_kp[0]/s_n, s_sum_kp[1]/s_n, s_sum_kp[2]/s_n,
                       s_sum_kp[3]/s_n, s_sum_kp[4]/s_n);
                printf("[校准] 样本数=%d 文件已保存\n", s_n);
            } else {
                if (s_lbl_stat) lv_label_set_text(s_lbl_stat, "失败: 未检测到人物");
            }
            if (s_lbl_cnt) lv_label_set_text(s_lbl_cnt, "");
        }
    }
}

static void on_start_calib(lv_event_t* e) {
    (void)e;
    if (s_cs==CS_COUNTDOWN||s_cs==CS_COLLECTING) return;
    s_cs=CS_COUNTDOWN; s_countdown=3;
    if (s_lbl_stat) lv_label_set_text(s_lbl_stat, "准备校准...");
    if (s_lbl_cnt) lv_label_set_text(s_lbl_cnt, "3");
    if (s_cal_timer) lv_timer_del(s_cal_timer);
    s_cal_timer = lv_timer_create(calib_timer_cb, 1000, nullptr);
}

/* ========== 创建界面 ========== */
lv_obj_t* calibration_screen_create(void)
{
    s_screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_screen, C_BG, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* 预览图像 */
    s_preview = lv_image_create(s_screen);
    lv_obj_set_pos(s_preview, 0, 0); lv_obj_set_size(s_preview, 1024, 600);

    /* 人形引导框 */
    int hw=80,hh=90,hx=(1024-hw)/2,hy=70;
    mk_dash_box(s_screen, hx, hy, hw, hh, 40);
    int bw=200,bh=240,bx=(1024-bw)/2,by=hy+hh-8;
    mk_dash_box(s_screen, bx, by, bw, bh, 20);

    /* 提示 */
    lv_obj_t* hint = lv_label_create(s_screen);
    lv_label_set_text(hint, "请调整摄像头, 将上半身置于虚线框内");
    lv_obj_set_style_text_font(hint, &ui_font_Font1, 0);
    lv_obj_set_style_text_color(hint, C_GREEN, 0);
    lv_obj_set_x(hint, 0); lv_obj_set_y(hint, by+bh+14);
    lv_obj_set_align(hint, LV_ALIGN_TOP_MID);

    /* 倒计时大字 */
    s_lbl_cnt = lv_label_create(s_screen); lv_label_set_text(s_lbl_cnt, "");
    lv_obj_set_style_text_font(s_lbl_cnt, &ui_font_Font3, 0);
    lv_obj_set_style_text_color(s_lbl_cnt, C_GREEN, 0);
    lv_obj_align(s_lbl_cnt, LV_ALIGN_CENTER, 0, -10);

    /* 状态 */
    s_lbl_stat = lv_label_create(s_screen); lv_label_set_text(s_lbl_stat, "");
    lv_obj_set_style_text_font(s_lbl_stat, &ui_font_Font1, 0);
    lv_obj_set_style_text_color(s_lbl_stat, lv_color_hex(0xF59E0B), 0);
    lv_obj_align(s_lbl_stat, LV_ALIGN_CENTER, 0, 30);

    /* 顶栏 */
    lv_obj_t* top = lv_obj_create(s_screen);
    lv_obj_set_pos(top, 0, 0); lv_obj_set_size(top, 1024, 48);
    lv_obj_set_style_bg_color(top, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(top, LV_OPA_60, 0);
    lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* btn = lv_button_create(top);
    lv_obj_set_pos(btn, 12, 7); lv_obj_set_size(btn, 64, 34);
    lv_obj_set_style_bg_color(btn, C_BLUE, 0); lv_obj_set_style_radius(btn, 6, 0);
    lv_obj_t* bl = lv_label_create(btn); lv_label_set_text(bl, "< 返回");
    lv_obj_set_style_text_font(bl, &ui_font_Font1, 0); lv_obj_set_style_text_color(bl, C_TEXT, 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(btn, [](lv_event_t*){ calibration_screen_on_leave(); lv_screen_load(ui_Screen1); }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* tt = lv_label_create(top);
    lv_label_set_text(tt, "相机校准"); lv_obj_set_style_text_font(tt, &ui_font_Font1, 0);
    lv_obj_set_style_text_color(tt, C_TEXT, 0); lv_obj_set_x(tt, 0); lv_obj_set_y(tt, 8);
    lv_obj_set_align(tt, LV_ALIGN_TOP_MID);

    /* 底栏 + 开始按钮 */
    lv_obj_t* bot = lv_obj_create(s_screen);
    lv_obj_set_pos(bot, 0, 548); lv_obj_set_size(bot, 1024, 52);
    lv_obj_set_style_bg_color(bot, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bot, LV_OPA_60, 0);
    lv_obj_set_style_border_width(bot, 0, 0); lv_obj_set_style_pad_all(bot, 0, 0);
    lv_obj_remove_flag(bot, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* cal_btn = lv_button_create(bot);
    lv_obj_set_size(cal_btn, 200, 40); lv_obj_set_style_bg_color(cal_btn, C_GREEN, 0);
    lv_obj_set_style_radius(cal_btn, 8, 0); lv_obj_align(cal_btn, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t* cl = lv_label_create(cal_btn); lv_label_set_text(cl, "开始校准");
    lv_obj_set_style_text_font(cl, &ui_font_Font1, 0); lv_obj_set_style_text_color(cl, C_TEXT, 0);
    lv_obj_center(cl);
    lv_obj_add_event_cb(cal_btn, on_start_calib, LV_EVENT_CLICKED, nullptr);

    return s_screen;
}

void calibration_screen_show(void) {
    if (!s_screen) s_screen = calibration_screen_create();
    lv_screen_load(s_screen);
    if (g_calib_active_cb) g_calib_active_cb(true);
    if (!s_prev_timer) s_prev_timer = lv_timer_create(prev_timer_cb, 100, nullptr);
}

void calibration_screen_on_leave(void) {
    s_cs = CS_IDLE;
    if (g_calib_active_cb) g_calib_active_cb(false);
    if (g_calib_ctrl_cb) g_calib_ctrl_cb(false);
    if (s_cal_timer) { lv_timer_del(s_cal_timer); s_cal_timer = nullptr; }
    if (s_prev_timer) { lv_timer_del(s_prev_timer); s_prev_timer = nullptr; }
}

lv_obj_t* calibration_screen_get_preview_image(void) { return s_preview; }

void calibration_screen_create_entry_btn(void) {
    lv_obj_t* btn = lv_imagebutton_create(ui_Screen1);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/calib_icon.png", NULL);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, "A:assets/calib_icon.png", NULL);
    lv_obj_set_size(btn, 64, 64);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_set_x(btn, 320); lv_obj_set_y(btn, 62);
    lv_obj_set_align(btn, LV_ALIGN_CENTER);
    lv_obj_add_event_cb(btn, [](lv_event_t*){ calibration_screen_show(); }, LV_EVENT_CLICKED, NULL);
}
