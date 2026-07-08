#include "voice_input.h"
#include "ui.h"
#include "ui_passing.h"
#include "ai_manager.h"
#include "main.h"
#include "llm/conversation.h"
#include "asr/asr_client.h"
#include "wifi_manager.h"
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>
#include <chrono>
#include <vector>
#include <cstdint>
#include <fstream>
#include <sstream>

/* ============================================================================
 * 日常对话 (全局, 摘要记忆)
 * ============================================================================ */
static Conversation g_casual_chat(
    "你是一个友好的 AI 语音助手。"
    "用户的输入来自语音识别, 可能有错误。请结合上下文往最合理的方向理解。"
    "回复用口语化中文, 每句50字以内。");

/* ============================================================================
 * 常量
 * ============================================================================ */
#define VOICE_FILE       "./voice.wav"
#define VOICE_MONO_FILE  "./voice_mono.wav"
#define HISTORY_PATH     "/userdata/chat_history.txt"
#define BUBBLE_W_MAX     400
#define BUBBLE_PAD       12
#define AUTO_CLOSE_SEC   15       // 无操作15秒自动关闭

static lv_obj_t*  s_btn         = nullptr;
static lv_obj_t*  s_overlay     = nullptr;
static lv_obj_t*  s_msg_area    = nullptr;
static lv_obj_t*  s_rec_hint    = nullptr;
static lv_timer_t* s_close_timer = nullptr;
static bool        s_recording  = false;
static int         s_msg_count  = 0;
extern lv_font_t* g_noto_20;
static inline const lv_font_t* my_font() { return g_noto_20 ? g_noto_20 : &ui_font_Font1; }

static std::string s_today_date;  // "YYYYMMDD" 用于每日清空

/* 前向声明 */
static lv_obj_t* add_bubble(const char* text, bool is_user);

/* ============================================================================
 * 历史记录: 文件读写
 * ============================================================================ */
static std::string today_str() {
    time_t now = time(nullptr);
    struct tm* t = localtime(&now);
    char buf[16];
    snprintf(buf, sizeof(buf), "%04d%02d%02d", t->tm_year+1900, t->tm_mon+1, t->tm_mday);
    return buf;
}

static void history_save(const std::string& role, const std::string& text) {
    std::string date = today_str();
    // 新的一天, 清空旧文件
    if (date != s_today_date) {
        s_today_date = date;
        FILE* f = fopen(HISTORY_PATH, "w");
        if (f) fclose(f);
    }
    FILE* f = fopen(HISTORY_PATH, "a");
    if (!f) return;
    fprintf(f, "%s|%s\n", role.c_str(), text.c_str());
    fclose(f);
}

static void history_load() {
    s_today_date = today_str();
    FILE* f = fopen(HISTORY_PATH, "r");
    if (!f) return;
    char line[1024];
    // 检查日期: 如果首行日期不是今天, 清空
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = 0;
        char* sep = strchr(line, '|');
        if (!sep) continue;
        *sep = 0;
        const char* role = line;
        const char* text = sep + 1;
        add_bubble(text, strcmp(role, "user") == 0);
    }
    fclose(f);
    /* 滚到底部 */
    if (s_msg_area) {
        uint32_t n = lv_obj_get_child_cnt(s_msg_area);
        if (n > 0) lv_obj_scroll_to_view(lv_obj_get_child(s_msg_area, n - 1), LV_ANIM_OFF);
    }
}

/* ============================================================================
 * 辅助
 * ============================================================================ */
static void save_mono_wav(const char* path, const std::vector<float>& audio) {
    FILE* f = fopen(path, "wb"); if (!f) return;
    int rate=16000, bits=16, ch=1, ds=audio.size()*2, fs=36+ds;
    auto w32=[&](int v){fwrite(&v,1,4,f);};
    auto w16=[&](short v){fwrite(&v,1,2,f);};
    fwrite("RIFF",1,4,f); w32(fs); fwrite("WAVE",1,4,f);
    fwrite("fmt ",1,4,f); w32(16); w16(1); w16(ch); w32(rate);
    w32(rate*ch*2); w16(ch*2); w16(bits);
    fwrite("data",1,4,f); w32(ds);
    for(float s:audio){short v=(short)(s*32767.0f);fwrite(&v,1,2,f);}
    fclose(f);
}

static std::vector<float> load_wav(const char* path) {
    std::vector<float> audio;
    FILE* f = fopen(path, "rb"); if (!f) return audio;
    char id[5]={}; int32_t cs=0, rate=16000; uint16_t ch=1, bits=16;
    fread(id,1,4,f); fseek(f,4,SEEK_CUR); fread(id,1,4,f);
    while(fread(id,1,4,f)==4){ fread(&cs,4,1,f);
        if(strncmp(id,"fmt ",4)==0){fseek(f,2,SEEK_CUR);fread(&ch,2,1,f);fread(&rate,4,1,f);fseek(f,6,SEEK_CUR);fread(&bits,2,1,f);if(cs>16)fseek(f,cs-16,SEEK_CUR);}
        else if(strncmp(id,"data",4)==0)break; else fseek(f,cs,SEEK_CUR); }
    int bs=bits/8, n=cs/bs; std::vector<int16_t> pcm(n); fread(pcm.data(),1,cs,f); fclose(f);
    if(ch==2){size_t m=n/2;audio.resize(m);for(size_t i=0;i<m;i++)audio[i]=pcm[i*2]/32768.0f;}
    else{audio.resize(n);for(int i=0;i<n;i++)audio[i]=pcm[i]/32768.0f;}
    return audio;
}

/* ============================================================================
 * 自动关闭计时器
 * ============================================================================ */
static void close_overlay();

static void close_timer_cb(lv_timer_t*) {
    if (s_recording) return;  // 录音中不关闭
    printf("[语音] %ds 无操作, 自动关闭\n", AUTO_CLOSE_SEC);
    close_overlay();
}

static void reset_close_timer() {
    if (s_close_timer) lv_timer_del(s_close_timer);
    s_close_timer = lv_timer_create(close_timer_cb, AUTO_CLOSE_SEC * 1000, nullptr);
    lv_timer_set_repeat_count(s_close_timer, 1);
}

/* ============================================================================
 * 气泡
 * ============================================================================ */
static lv_obj_t* add_bubble(const char* text, bool is_user) {
    if (!s_msg_area) return nullptr;

    lv_obj_t* row = lv_obj_create(s_msg_area);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(row, 4, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    if (is_user) lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* bubble = lv_obj_create(row);
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_width(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(bubble, BUBBLE_W_MAX, 0);
    lv_obj_set_style_pad_all(bubble, BUBBLE_PAD, 0);
    lv_obj_set_style_radius(bubble, 12, 0);
    lv_obj_set_style_border_width(bubble, 0, 0);
    lv_obj_set_style_bg_color(bubble, is_user ? lv_color_hex(0x2563EB) : lv_color_hex(0x334155), 0);
    lv_obj_remove_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* label = lv_label_create(bubble);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, BUBBLE_W_MAX - BUBBLE_PAD * 2);
    lv_obj_set_style_text_font(label, my_font(), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xE0E8F0), 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);

    lv_obj_t* who = lv_label_create(row);
    lv_label_set_text(who, is_user ? "我" : "AI");
    lv_obj_set_style_text_font(who, my_font(), 0);
    lv_obj_set_style_text_color(who, lv_color_hex(0x94A3B8), 0);

    if (!is_user) lv_obj_move_to_index(who, 0);
    else lv_obj_move_to_index(bubble, 0);

    lv_obj_scroll_to_view(bubble, LV_ANIM_ON);

    /* 限制消息数量, 超过20条删最旧的 */
    if (++s_msg_count > 20) {
        lv_obj_t* first = lv_obj_get_child(s_msg_area, 0);
        if (first) lv_obj_del(first);
        s_msg_count--;
    }
    return bubble;
}

/* ============================================================================
 * 蒙板
 * ============================================================================ */
static void close_overlay() {
    if (s_close_timer) { lv_timer_del(s_close_timer); s_close_timer = nullptr; }
    if (s_overlay) { lv_obj_del(s_overlay); s_overlay = nullptr; }
    s_msg_area = nullptr;
    s_rec_hint = nullptr;
    s_msg_count = 0;
    s_recording = false;
    lv_obj_set_style_bg_color(s_btn, lv_color_hex(0x3B82F6), LV_STATE_DEFAULT);
    system("killall arecord 2>/dev/null");
    AI_Scheduler.task_start_now("pose_model");
    AI_Scheduler.task_start_now("od_model");
}

static lv_obj_t* create_chat_overlay() {
    lv_obj_t* ov = lv_obj_create(lv_layer_top());
    lv_obj_set_size(ov, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_60, 0);
    lv_obj_set_style_border_width(ov, 0, 0);
    lv_obj_set_style_pad_all(ov, 0, 0);
    lv_obj_remove_flag(ov, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏 */
    lv_obj_t* topbar = lv_obj_create(ov);
    lv_obj_set_size(topbar, lv_pct(100), 48);
    lv_obj_set_style_bg_color(topbar, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_style_pad_all(topbar, 8, 0);
    lv_obj_remove_flag(topbar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t* title = lv_label_create(topbar);
    lv_label_set_text(title, "语音对话");
    lv_obj_set_style_text_font(title, my_font(), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xE0E8F0), 0);

    lv_obj_t* exit_btn = lv_button_create(topbar);
    lv_obj_set_size(exit_btn, 36, 36);
    lv_obj_set_style_bg_color(exit_btn, lv_color_hex(0xEF4444), 0);
    lv_obj_set_style_radius(exit_btn, 6, 0);
    lv_obj_t* exit_lbl = lv_label_create(exit_btn);
    lv_label_set_text(exit_lbl, "X");
    lv_obj_center(exit_lbl);
    lv_obj_add_event_cb(exit_btn, [](lv_event_t*) { close_overlay(); }, LV_EVENT_CLICKED, nullptr);

    /* 消息区域 */
    s_msg_area = lv_obj_create(ov);
    lv_obj_set_size(s_msg_area, lv_pct(100), lv_pct(75));
    lv_obj_set_pos(s_msg_area, 0, 48);
    lv_obj_set_style_bg_opa(s_msg_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_msg_area, 0, 0);
    lv_obj_set_style_pad_all(s_msg_area, 8, 0);
    lv_obj_set_flex_flow(s_msg_area, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(s_msg_area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_msg_area, [](lv_event_t*) { reset_close_timer(); }, LV_EVENT_SCROLL, nullptr);

    /* 录音提示 */
    s_rec_hint = lv_label_create(ov);
    lv_label_set_text(s_rec_hint, "");
    lv_obj_set_style_text_font(s_rec_hint, my_font(), 0);
    lv_obj_set_style_text_color(s_rec_hint, lv_color_hex(0xEF4444), 0);
    lv_obj_align(s_rec_hint, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_add_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);

    /* 加载今日历史 */
    history_load();

    /* 按钮提到最前, 不被蒙板遮挡 */
    if (s_btn) lv_obj_move_foreground(s_btn);

    return ov;
}

/* ============================================================================
 * 识别回调
 * ============================================================================ */
static void on_text_recognized(const std::string& text) {
    history_save("user", text);

    lv_async_call([](void* data) {
        std::string* txt = (std::string*)data;
        add_bubble(txt->c_str(), true);
        reset_close_timer();
        delete txt;
    }, new std::string(text));

    g_casual_chat.ask(text, [](bool ok, const std::string& reply) {
        if (ok && !reply.empty()) {
            history_save("ai", reply);
            lv_async_call([](void* data) {
                std::string* r = (std::string*)data;
                add_bubble(r->c_str(), false);
                reset_close_timer();
                delete r;
            }, new std::string(reply));
        }
    });
}

static void process_audio(const std::vector<float>& audio) {
    bool wifi_online = !my_wifi.getCurrentSSID().empty();
    printf("[语音] WiFi=%s\n", wifi_online ? "在线" : "离线");

    if (wifi_online) {
        AsrClient::instance().recognize_pcm(audio, 16000,
            [audio](bool ok, const std::string& text) {
                if (ok && !text.empty()) {
                    printf("[语音] ASR: %s\n", text.c_str());
                    on_text_recognized(text);
                } else {
                    printf("[语音] ASR失败, Whisper...\n");
                    auto& m = AIModelManager::getInstance();
                    std::string r = m.Whisper_Run(audio, true);
                    if (!r.empty()) { printf("[语音] Whisper: %s\n", r.c_str()); on_text_recognized(r); }
                }
            });
    } else {
        auto& m = AIModelManager::getInstance();
        std::string r = m.Whisper_Run(audio, true);
        if (!r.empty()) { printf("[语音] Whisper: %s\n", r.c_str()); on_text_recognized(r); }
    }
}

/* ============================================================================
 * 长按 / 松开
 * ============================================================================ */
static void on_long_press(lv_event_t* e) {
    if (s_recording) return;
    printf("[语音] 录音开始\n");

    AI_Scheduler.task_stop("pose_model");
    AI_Scheduler.task_stop("od_model");

    lv_obj_set_style_bg_color(s_btn, lv_color_hex(0xEF4444), LV_STATE_DEFAULT);

    if (!s_overlay) {
        s_overlay = create_chat_overlay();
    }

    lv_obj_remove_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_rec_hint, "录音中...");
    if (s_close_timer) { lv_timer_del(s_close_timer); s_close_timer = nullptr; }

    system("killall arecord 2>/dev/null");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    system("arecord -D plughw:0,0 -f S16_LE -r 16000 -c 2 " VOICE_FILE " -q &");
    s_recording = true;
}

static void on_release(lv_event_t* e) {
    if (!s_recording) return;
    s_recording = false;
    printf("[语音] 录音结束\n");

    system("killall arecord 2>/dev/null");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    lv_obj_add_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_rec_hint, "识别中...");
    lv_obj_remove_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_style_bg_color(s_btn, lv_color_hex(0x3B82F6), LV_STATE_DEFAULT);
    AI_Scheduler.task_start_now("pose_model");
    AI_Scheduler.task_start_now("od_model");

    std::vector<float> audio = load_wav(VOICE_FILE);
    printf("[语音] %zu 采样 (%.1fs)\n", audio.size(), audio.size()/16000.0f);
    save_mono_wav(VOICE_MONO_FILE, audio);

    if (audio.size() < 16000) {
        printf("[语音] 太短\n");
        lv_label_set_text(s_rec_hint, "太短, 请重试");
        reset_close_timer();
        return;
    }

    process_audio(audio);

    lv_async_call([](void*) {
        lv_obj_add_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);
    }, nullptr);

    reset_close_timer();
}

/* ============================================================================
 * 按钮
 * ============================================================================ */
lv_obj_t* voice_input_create_entry_btn(void) {
    /* 放在最顶层, 所有界面都可见 */
    s_btn = lv_imagebutton_create(lv_layer_top());
    lv_imagebutton_set_src(s_btn, LV_IMAGEBUTTON_STATE_RELEASED,
                           NULL, "A:assets/voice_input.png", NULL);
    lv_imagebutton_set_src(s_btn, LV_IMAGEBUTTON_STATE_PRESSED,
                           NULL, "A:assets/voice_input.png", NULL);
    lv_obj_set_size(s_btn, 64, 64);
    lv_obj_set_style_bg_opa(s_btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_set_align(s_btn, LV_ALIGN_BOTTOM_MID);
    lv_obj_set_y(s_btn, -10);

    lv_obj_add_event_cb(s_btn, on_long_press, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(s_btn, on_release, LV_EVENT_RELEASED, nullptr);

    printf("[语音] 按钮已创建 (顶层)\n");
    return s_btn;
}

void voice_input_hide_btn(void) {
    if (s_btn) lv_obj_add_flag(s_btn, LV_OBJ_FLAG_HIDDEN);
}

void voice_input_show_btn(void) {
    if (s_btn) lv_obj_remove_flag(s_btn, LV_OBJ_FLAG_HIDDEN);
}
