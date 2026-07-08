#include "health_profile_screen.h"
#include "ui.h"
#include "ui_passing.h"
#include "pinyin_dict.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <fstream>
#include <sstream>
#include <vector>

#define PROFILE_PATH "/userdata/health_profile.txt"

static lv_obj_t* s_screen     = nullptr;
static lv_obj_t* s_kb         = nullptr;
static lv_obj_t* s_pinyin_ime = nullptr;
static lv_obj_t* s_voice_hint = nullptr;
static lv_obj_t* s_voice_btn  = nullptr;
static lv_obj_t* s_active_ta  = nullptr;  // 当前激活的输入框
static bool       s_recording  = false;

/* ── 输入控件 ── */
static lv_obj_t* t_age     = nullptr;
static lv_obj_t* t_height  = nullptr;
static lv_obj_t* t_weight  = nullptr;
static lv_obj_t* t_history = nullptr;
static lv_obj_t* t_meds    = nullptr;
static lv_obj_t* t_allergy = nullptr;

/* 单选框组 */
static lv_obj_t* g_gender[2] = {nullptr};
static lv_obj_t* g_smoke[2]  = {nullptr};
static lv_obj_t* g_drink[2]  = {nullptr};
static lv_obj_t* g_sleep[3]  = {nullptr};

static int g_gender_val = 0, g_smoke_val = 0, g_drink_val = 0, g_sleep_val = 0;

/* ── 字体 ── */
extern lv_font_t* g_noto_20;
static inline const lv_font_t* f() { return g_noto_20 ? g_noto_20 : &ui_font_Font1; }

/* ============================================================================
 * 文件 保存/加载
 * ============================================================================ */
static std::string read_val(const char* key) {
    FILE* fp = fopen(PROFILE_PATH, "r"); if (!fp) return "";
    char line[512]; std::string k(key); k += "=";
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, k.c_str(), k.size()) == 0) {
            fclose(fp); std::string v = line + k.size();
            while (!v.empty() && (v.back()=='\n'||v.back()=='\r')) v.pop_back();
            return v;
        }
    }
    fclose(fp); return "";
}
static void save_val(const char* key, const std::string& val) {
    std::string all, k(key); k += "=";
    FILE* fp = fopen(PROFILE_PATH, "r"); if (fp) { char b[512]; while (fgets(b,sizeof(b),fp)) all+=b; fclose(fp); }
    std::istringstream ss(all); std::string line, out;
    while (std::getline(ss, line)) {
        if (line.empty()||line[0]=='\r') continue;
        if (strncmp(line.c_str(),k.c_str(),k.size())==0) { out+=k+val+"\n"; k=""; }
        else out+=line+"\n";
    }
    if (!k.empty()) out+=k+val+"\n";
    fp=fopen(PROFILE_PATH,"w"); if(fp){fputs(out.c_str(),fp);fclose(fp);}
}
static void load_all() {
    { std::string v=read_val("age");    if(!v.empty()) lv_textarea_set_text(t_age,v.c_str()); }
    { int idx=atoi(read_val("gender").c_str()); g_gender_val=idx>=0?idx:0; }
    { std::string v=read_val("height"); if(!v.empty()) lv_textarea_set_text(t_height,v.c_str()); }
    { std::string v=read_val("weight"); if(!v.empty()) lv_textarea_set_text(t_weight,v.c_str()); }
    { std::string v=read_val("history"); if(!v.empty()) lv_textarea_set_text(t_history,v.c_str()); }
    { std::string v=read_val("meds");    if(!v.empty()) lv_textarea_set_text(t_meds,v.c_str()); }
    { std::string v=read_val("allergy"); if(!v.empty()) lv_textarea_set_text(t_allergy,v.c_str()); }
    { int idx=atoi(read_val("smoke").c_str());  g_smoke_val=idx>=0?idx:0; }
    { int idx=atoi(read_val("drink").c_str());  g_drink_val=idx>=0?idx:0; }
    { int idx=atoi(read_val("sleep").c_str());  g_sleep_val=idx>=0?idx:0; }
    // 设置 radio 初始选中状态
    if(g_gender_val==0&&g_gender[0]) lv_obj_add_state(g_gender[0],LV_STATE_CHECKED);
    else if(g_gender[1]) lv_obj_add_state(g_gender[1],LV_STATE_CHECKED);
    if(g_smoke_val==0&&g_smoke[0]) lv_obj_add_state(g_smoke[0],LV_STATE_CHECKED);
    else if(g_smoke[1]) lv_obj_add_state(g_smoke[1],LV_STATE_CHECKED);
    if(g_drink_val==0&&g_drink[0]) lv_obj_add_state(g_drink[0],LV_STATE_CHECKED);
    else if(g_drink[1]) lv_obj_add_state(g_drink[1],LV_STATE_CHECKED);
    if(g_sleep_val==0&&g_sleep[0]) lv_obj_add_state(g_sleep[0],LV_STATE_CHECKED);
    else if(g_sleep_val==1&&g_sleep[1]) lv_obj_add_state(g_sleep[1],LV_STATE_CHECKED);
    else if(g_sleep[2]) lv_obj_add_state(g_sleep[2],LV_STATE_CHECKED);
}

/* 保存成功弹窗 */
static void toast(const char* msg) {
    lv_obj_t* t = lv_label_create(lv_layer_top());
    lv_label_set_text(t, msg);
    lv_obj_set_style_text_font(t, f(), 0); lv_obj_set_style_text_color(t, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(0x1E293B), 0); lv_obj_set_style_bg_opa(t, LV_OPA_90, 0);
    lv_obj_set_style_pad_all(t, 16, 0); lv_obj_set_style_radius(t, 8, 0);
    lv_obj_center(t);
    lv_timer_t* tm = lv_timer_create([](lv_timer_t* tt){ lv_obj_del((lv_obj_t*)lv_timer_get_user_data(tt)); }, 2000, t);
    lv_timer_set_repeat_count(tm, 1);
}

/* ============================================================================
 * 26键拼音键盘 (严格参照 ai_health_screen)
 * ============================================================================ */
static void show_kb(lv_obj_t* ta) {
    if (!s_kb || !s_pinyin_ime) return;
    lv_keyboard_set_textarea(s_kb, ta);
    lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_kb);
    lv_obj_remove_flag(s_pinyin_ime, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_pinyin_ime);
    lv_obj_t* c = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
    if (c) { lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(c); }
    if (s_voice_btn) lv_obj_remove_flag(s_voice_btn, LV_OBJ_FLAG_HIDDEN);
    /* 延迟设置按钮字体 */
    lv_timer_create([](lv_timer_t* t) {
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(s_kb); i++) {
            lv_obj_t* btn = lv_obj_get_child(s_kb, i);
            if (!btn) continue;
            lv_obj_set_style_text_font(btn, f(), 0);
            for (uint32_t j = 0; j < lv_obj_get_child_cnt(btn); j++)
                lv_obj_set_style_text_font(lv_obj_get_child(btn, j), f(), 0);
        }
        lv_timer_del(t);
    }, 200, nullptr);
}
static void hide_kb() {
    if (s_kb) lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_pinyin_ime) {
        lv_obj_add_flag(s_pinyin_ime, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t* c = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
        if (c) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_voice_btn) lv_obj_add_flag(s_voice_btn, LV_OBJ_FLAG_HIDDEN);
}

/* ============================================================================
 * 辅助
 * ============================================================================ */
static lv_obj_t* make_row(lv_obj_t* parent) {
    lv_obj_t* r = lv_obj_create(parent);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(r, 6, 0); lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

static lv_obj_t* make_ta(lv_obj_t* parent, int w, bool with_kb = false) {
    lv_obj_t* ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, w, 40); lv_textarea_set_one_line(ta, true);
    lv_obj_set_style_text_font(ta, f(), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(0xCBD5E1), 0);
    if (with_kb) {
        lv_obj_add_event_cb(ta, [](lv_event_t* e){
            lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_FOCUSED) {
                s_active_ta = (lv_obj_t*)lv_event_get_target(e);
                show_kb(s_active_ta);
            } else if (code == LV_EVENT_DEFOCUSED) {
                hide_kb();
            }
        }, LV_EVENT_ALL, nullptr);
    }
    return ta;
}

static lv_obj_t* make_lbl(lv_obj_t* parent, const char* text, int w) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text); lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, f(), 0); lv_obj_set_style_text_color(l, lv_color_hex(0x475569), 0);
    return l;
}

static lv_obj_t* make_block(lv_obj_t* parent, const char* title) {
    lv_obj_t* b = lv_obj_create(parent);
    lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xF0F4F8), 0);
    lv_obj_set_style_border_width(b, 0, 0); lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_pad_all(b, 12, 0); lv_obj_set_style_margin_all(b, 8, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* ttl = lv_label_create(b);
    lv_label_set_text(ttl, title); lv_obj_set_style_text_font(ttl, f(), 0);
    lv_obj_set_style_text_color(ttl, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_margin_bottom(ttl, 8, 0);
    return b;
}

static lv_obj_t* make_btn(lv_obj_t* parent, const char* text) {
    lv_obj_t* btn = lv_button_create(parent); lv_obj_set_size(btn, 80, 36);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x22C55E), 0); lv_obj_set_style_radius(btn, 6, 0);
    lv_obj_t* l = lv_label_create(btn); lv_label_set_text(l, text); lv_obj_center(l);
    lv_obj_set_style_text_font(l, f(), 0);
    return btn;
}

/* 通用单选框创建 */
static lv_obj_t* make_cb(lv_obj_t* parent, const char* text) {
    lv_obj_t* cb = lv_checkbox_create(parent);
    lv_checkbox_set_text(cb, text);
    lv_obj_set_style_text_font(cb, f(), 0);
    lv_obj_set_style_text_color(cb, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_margin_right(cb, 20, 0);
    return cb;
}

/* ============================================================================
 * 主界面
 * ============================================================================ */
lv_obj_t* health_profile_screen_create(void) {
    s_screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0); lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏 */
    lv_obj_t* top = lv_obj_create(s_screen);
    lv_obj_set_size(top, lv_pct(100), 44); lv_obj_set_style_bg_color(top, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(top, 0, 0); lv_obj_set_style_pad_all(top, 8, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t* back = lv_button_create(top); lv_obj_set_size(back, 64, 34);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x475569), 0); lv_obj_set_style_radius(back, 6, 0);
    lv_obj_t* bl = lv_label_create(back); lv_label_set_text(bl, "< 返回"); lv_obj_center(bl);
    lv_obj_set_style_text_font(bl, f(), 0);
    lv_obj_add_event_cb(back, [](lv_event_t*){ hide_kb(); lv_screen_load(ui_Screen1); }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* title = lv_label_create(top);
    lv_label_set_text(title, "健康档案"); lv_obj_set_style_text_font(title, f(), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xE0E8F0), 0);

    lv_obj_t* dummy = lv_obj_create(top); lv_obj_set_size(dummy, 64, 1);
    lv_obj_set_style_bg_opa(dummy, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(dummy, 0, 0);

    /* ── 26键拼音键盘 (100% 复制 ai_health_screen) ── */
    s_kb = lv_keyboard_create(s_screen);
  lv_obj_set_size(s_kb, 800, 190);
    lv_obj_set_pos(s_kb, 30, 210);
    lv_obj_set_align(s_kb, LV_ALIGN_CENTER);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(s_kb, t_age);  // 初始绑定任意textarea

    s_pinyin_ime = lv_ime_pinyin_create(s_screen);
    lv_ime_pinyin_set_keyboard(s_pinyin_ime, s_kb);
    lv_ime_pinyin_set_dict(s_pinyin_ime, g_pinyin_dict);
    lv_ime_pinyin_set_mode(s_pinyin_ime, LV_IME_PINYIN_MODE_K26);
    lv_obj_set_style_text_font(s_pinyin_ime, f(), 0);

    lv_obj_t* cand = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
    lv_obj_set_style_text_font(cand, f(), 0);
    lv_obj_set_size(cand, 600, 44);
    lv_obj_set_pos(cand, 0, 90);
    lv_obj_set_align(cand, LV_ALIGN_CENTER);
    lv_obj_set_style_bg_color(cand, lv_color_hex(0xE8E8E8), 0);
    lv_obj_set_style_bg_opa(cand, LV_OPA_COVER, 0);
    lv_obj_add_flag(cand, LV_OBJ_FLAG_HIDDEN);

    /* 语音提示 (顶层) */
    s_voice_hint = lv_label_create(lv_layer_top());
    lv_label_set_text(s_voice_hint, "");
    lv_obj_set_style_text_font(s_voice_hint, f(), 0);
    lv_obj_set_style_text_color(s_voice_hint, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_bg_color(s_voice_hint, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_bg_opa(s_voice_hint, LV_OPA_90, 0);
    lv_obj_set_style_pad_all(s_voice_hint, 12, 0);
    lv_obj_set_style_radius(s_voice_hint, 8, 0);
    lv_obj_center(s_voice_hint);
    lv_obj_add_flag(s_voice_hint, LV_OBJ_FLAG_HIDDEN);

    /* 语音输入按钮 (顶层, 与键盘同显隐) */
    s_voice_btn = lv_imagebutton_create(lv_layer_top());
    lv_imagebutton_set_src(s_voice_btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/voice.png", NULL);
    lv_obj_set_size(s_voice_btn, 36, 36);
    lv_obj_set_pos(s_voice_btn, 820, 374);
    lv_obj_set_style_bg_opa(s_voice_btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_add_flag(s_voice_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_voice_btn, [](lv_event_t*){
        if (s_recording) return;
        s_recording = true;
        lv_obj_remove_flag(s_voice_hint, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_voice_hint, "请说话...");
        system("killall arecord 2>/dev/null");
        system("arecord -D plughw:0,0 -f S16_LE -r 16000 -c 2 /tmp/voice_profile.wav -q &");
    }, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(s_voice_btn, [](lv_event_t*){
        if (!s_recording) return;
        s_recording = false;
        system("killall arecord 2>/dev/null");
        lv_label_set_text(s_voice_hint, "识别中...");
        // 读 WAV → PCM
        std::thread([](){
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            FILE* f = fopen("/tmp/voice_profile.wav","rb"); if(!f){ lv_async_call([](void*){ lv_obj_add_flag(s_voice_hint,LV_OBJ_FLAG_HIDDEN); },nullptr); return; }
            fseek(f,44,SEEK_SET); std::vector<int16_t> pcm; int16_t s;
            while(fread(&s,2,1,f)==1) pcm.push_back(s); fclose(f);
            if(pcm.size()<32000) { lv_async_call([](void*){ lv_obj_add_flag(s_voice_hint,LV_OBJ_FLAG_HIDDEN); },nullptr); return; }
            std::vector<float> audio(pcm.size()/2);
            for(size_t i=0;i<audio.size();i++) audio[i]=pcm[i*2]/32768.0f;
            // 调 ASR 回调
            extern void (*g_ai_health_asr)(const float*,int,int,void(*)(void*,const char*),void*);
            if(g_ai_health_asr) {
                auto* buf = new std::vector<float>(audio);
                g_ai_health_asr(buf->data(),buf->size(),16000,
                    [](void* ctx,const char* text){
                        delete (std::vector<float>*)ctx;
                        if(text&&text[0]&&s_active_ta){
                            std::string* copy = new std::string(text);
                            lv_async_call([](void* d){
                                std::string* s = (std::string*)d;
                                std::string cur = lv_textarea_get_text(s_active_ta);
                                cur += s->c_str();
                                lv_textarea_set_text(s_active_ta,cur.c_str());
                                lv_obj_add_flag(s_voice_hint,LV_OBJ_FLAG_HIDDEN);
                                delete s;
                            }, copy);
                        } else lv_async_call([](void*){ lv_obj_add_flag(s_voice_hint,LV_OBJ_FLAG_HIDDEN); },nullptr);
                    }, buf);
            } else lv_async_call([](void*){ lv_obj_add_flag(s_voice_hint,LV_OBJ_FLAG_HIDDEN); },nullptr);
        }).detach();
    }, LV_EVENT_RELEASED, nullptr);

     lv_obj_add_flag(s_pinyin_ime, LV_OBJ_FLAG_HIDDEN);

    /* 可滚动内容区 */
    lv_obj_t* scroll = lv_obj_create(s_screen);
    lv_obj_set_size(scroll, lv_pct(100), 600 - 44); lv_obj_set_pos(scroll, 0, 44);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(scroll, 0, 0);
    lv_obj_set_style_pad_all(scroll, 16, 0);
    lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(scroll, LV_OBJ_FLAG_SCROLLABLE);

    /* ==== 区块1: 身体指标 ==== */
    {
        lv_obj_t* blk = make_block(scroll, "身体指标");
        lv_obj_t* r = make_row(blk);
        make_lbl(r, "年龄", 40); t_age = make_ta(r, 80);
        lv_obj_t* u1 = lv_label_create(r); lv_label_set_text(u1, "岁"); lv_obj_set_style_text_font(u1, f(), 0);
        lv_obj_set_style_text_color(u1, lv_color_hex(0x94A3B8), 0);
        lv_obj_set_style_margin_right(u1, 30, 0);

        make_lbl(r, "性别", 40);
        g_gender[0] = make_cb(r, "男"); g_gender[1] = make_cb(r, "女");
        lv_obj_add_event_cb(g_gender[0], [](lv_event_t*){ g_gender_val=0; lv_obj_add_state(g_gender[0],LV_STATE_CHECKED); lv_obj_remove_state(g_gender[1],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_event_cb(g_gender[1], [](lv_event_t*){ g_gender_val=1; lv_obj_add_state(g_gender[1],LV_STATE_CHECKED); lv_obj_remove_state(g_gender[0],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);

        r = make_row(blk);
        make_lbl(r, "身高", 40); t_height = make_ta(r, 80);
        lv_obj_t* u2 = lv_label_create(r); lv_label_set_text(u2, "cm"); lv_obj_set_style_text_font(u2, f(), 0);
        lv_obj_set_style_text_color(u2, lv_color_hex(0x94A3B8), 0);
        lv_obj_set_style_margin_right(u2, 30, 0);

        make_lbl(r, "体重", 40); t_weight = make_ta(r, 80);
        lv_obj_t* u3 = lv_label_create(r); lv_label_set_text(u3, "kg"); lv_obj_set_style_text_font(u3, f(), 0);
        lv_obj_set_style_text_color(u3, lv_color_hex(0x94A3B8), 0);

        r = make_row(blk);
        lv_obj_t* btn = make_btn(r, "保存");
        lv_obj_add_event_cb(btn, [](lv_event_t*){
            save_val("age",    lv_textarea_get_text(t_age));
            save_val("gender", std::to_string(g_gender_val));
            save_val("height", lv_textarea_get_text(t_height));
            save_val("weight", lv_textarea_get_text(t_weight));
            hide_kb(); toast("保存成功");
        }, LV_EVENT_CLICKED, nullptr);
    }

    /* ==== 区块2: 健康背景 ==== */
    {
        lv_obj_t* blk = make_block(scroll, "健康背景");
        lv_obj_t* r = make_row(blk); make_lbl(r, "既往病史", 80); t_history = make_ta(r, 420, true);
        r = make_row(blk); make_lbl(r, "用药情况", 80); t_meds    = make_ta(r, 420, true);
        r = make_row(blk); make_lbl(r, "过敏史",   80); t_allergy = make_ta(r, 420, true);

        r = make_row(blk);
        lv_obj_t* btn = make_btn(r, "保存");
        lv_obj_set_style_margin_right(btn, 16, 0);
        lv_obj_add_event_cb(btn, [](lv_event_t*){
            save_val("history", lv_textarea_get_text(t_history));
            save_val("meds",    lv_textarea_get_text(t_meds));
            save_val("allergy", lv_textarea_get_text(t_allergy));
            hide_kb(); toast("保存成功");
        }, LV_EVENT_CLICKED, nullptr);

     
    }

    /* ==== 区块3: 生活习惯 ==== */
    {
        lv_obj_t* blk = make_block(scroll, "生活习惯");
        lv_obj_t* r = make_row(blk);
        make_lbl(r, "吸烟", 40);
        g_smoke[0] = make_cb(r, "否"); g_smoke[1] = make_cb(r, "是");
        lv_obj_add_event_cb(g_smoke[0], [](lv_event_t*){ g_smoke_val=0; lv_obj_add_state(g_smoke[0],LV_STATE_CHECKED); lv_obj_remove_state(g_smoke[1],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_event_cb(g_smoke[1], [](lv_event_t*){ g_smoke_val=1; lv_obj_add_state(g_smoke[1],LV_STATE_CHECKED); lv_obj_remove_state(g_smoke[0],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_set_style_margin_right(r, 10, 0);

        r = make_row(blk);
        make_lbl(r, "饮酒", 40);
        g_drink[0] = make_cb(r, "否"); g_drink[1] = make_cb(r, "是");
        lv_obj_add_event_cb(g_drink[0], [](lv_event_t*){ g_drink_val=0; lv_obj_add_state(g_drink[0],LV_STATE_CHECKED); lv_obj_remove_state(g_drink[1],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_event_cb(g_drink[1], [](lv_event_t*){ g_drink_val=1; lv_obj_add_state(g_drink[1],LV_STATE_CHECKED); lv_obj_remove_state(g_drink[0],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_set_style_margin_right(r, 10, 0);

        r = make_row(blk);
        make_lbl(r, "睡眠", 40);
        g_sleep[0] = make_cb(r, "好"); g_sleep[1] = make_cb(r, "一般"); g_sleep[2] = make_cb(r, "差");
        lv_obj_add_event_cb(g_sleep[0], [](lv_event_t*){ g_sleep_val=0; lv_obj_add_state(g_sleep[0],LV_STATE_CHECKED); lv_obj_remove_state(g_sleep[1],LV_STATE_CHECKED); lv_obj_remove_state(g_sleep[2],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_event_cb(g_sleep[1], [](lv_event_t*){ g_sleep_val=1; lv_obj_remove_state(g_sleep[0],LV_STATE_CHECKED); lv_obj_add_state(g_sleep[1],LV_STATE_CHECKED); lv_obj_remove_state(g_sleep[2],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_event_cb(g_sleep[2], [](lv_event_t*){ g_sleep_val=2; lv_obj_remove_state(g_sleep[0],LV_STATE_CHECKED); lv_obj_remove_state(g_sleep[1],LV_STATE_CHECKED); lv_obj_add_state(g_sleep[2],LV_STATE_CHECKED); }, LV_EVENT_VALUE_CHANGED, nullptr);

        r = make_row(blk);
        lv_obj_t* btn = make_btn(r, "保存");
        lv_obj_add_event_cb(btn, [](lv_event_t*){
            save_val("smoke", std::to_string(g_smoke_val));
            save_val("drink", std::to_string(g_drink_val));
            save_val("sleep", std::to_string(g_sleep_val));
            hide_kb(); toast("保存成功");
        }, LV_EVENT_CLICKED, nullptr);
    }

    load_all();
    return s_screen;
}

void health_profile_screen_show(void) {
    if (!s_screen) s_screen = health_profile_screen_create();
    lv_screen_load(s_screen);
}

void health_profile_screen_create_entry_btn(void) {
    lv_obj_t* btn = lv_imagebutton_create(ui_Screen1);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/health_profile_icon.png", NULL);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, "A:assets/health_profile_icon.png", NULL);
    lv_obj_set_size(btn, 64, 64);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_set_x(btn, 320); lv_obj_set_y(btn, -62);
    lv_obj_set_align(btn, LV_ALIGN_CENTER);
    lv_obj_add_event_cb(btn, [](lv_event_t*){ health_profile_screen_show(); }, LV_EVENT_CLICKED, nullptr);
}
