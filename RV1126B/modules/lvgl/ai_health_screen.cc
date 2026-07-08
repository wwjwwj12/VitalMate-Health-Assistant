#include "ai_health_screen.h"
#include "ui.h"
#include "ui_passing.h"
#include "pinyin_dict.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <dirent.h>

/* ============================================================================
 * 回调指针
 * ============================================================================ */
ai_health_asr_cb g_ai_health_asr = nullptr;
ai_health_llm_cb g_ai_health_llm = nullptr;
ai_health_ui_cb g_ai_health_on_enter = nullptr;
ai_health_ui_cb g_ai_health_on_leave = nullptr;

/* ============================================================================
 * 常量
 * ============================================================================ */
#define CONV_DIR       "/userdata/ai_health"
#define CONV_INDEX     "/userdata/ai_health/index.txt"
#define MAX_CONV       10
#define MAX_EXCHANGES  20
#define SIDEBAR_W      220
#define BUBBLE_W_MAX   340
#define BUBBLE_PAD     10

/* 动态字体 (如果加载了就用, 否则回退 Font1) */
extern lv_font_t* g_noto_20;
static inline const lv_font_t* my_font() { return g_noto_20 ? g_noto_20 : &ui_font_Font1; }

/* ============================================================================
 * 对话数据
 * ============================================================================ */
struct ConvInfo {
    std::string filename;   // 文件名 = conv_ID.txt
    std::string title;      // 第一句用户输入截取
    std::string id;
};

static std::vector<ConvInfo> s_convs;
static int                  s_active_idx = -1;
static std::string          s_summary;          // 当前对话的历史摘要
static lv_obj_t*            s_screen     = nullptr;
static lv_obj_t*            s_sidebar   = nullptr;
static lv_obj_t*            s_sidebar_list = nullptr;
static lv_obj_t*            s_chat_area = nullptr;
static lv_obj_t*            s_title_label = nullptr;
static lv_obj_t*            s_rec_hint  = nullptr;
static lv_obj_t*            s_voice_btn = nullptr;
static bool                 s_recording = false;

/* ============================================================================
 * 文件操作
 * ============================================================================ */
static void ensure_dir() { mkdir(CONV_DIR, 0755); }

static std::string conv_path(const std::string& id) {
    return std::string(CONV_DIR) + "/conv_" + id + ".txt";
}

static std::string gen_id() {
    char buf[32];
    time_t now = time(nullptr); struct tm* t = localtime(&now);
    snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
             t->tm_year+1900, t->tm_mon+1, t->tm_mday,
             t->tm_hour, t->tm_min, t->tm_sec);
    return buf;
}

static void save_index() {
    ensure_dir();
    FILE* f = fopen(CONV_INDEX, "w");
    if (!f) return;
    for (auto& c : s_convs) fprintf(f, "%s|%s\n", c.id.c_str(), c.title.c_str());
    fclose(f);
}

static void load_index() {
    s_convs.clear(); s_active_idx = -1;
    ensure_dir();
    FILE* f = fopen(CONV_INDEX, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1]=='\n'||line[len-1]=='\r')) line[--len]=0;
        char* sep = strchr(line, '|');
        if (!sep) continue;
        *sep = 0;
        ConvInfo ci;
        ci.id = line; ci.title = sep+1; ci.filename = conv_path(line);
        s_convs.push_back(ci);
    }
    fclose(f);
    // 限制数量
    while ((int)s_convs.size() > MAX_CONV) {
        std::string path = s_convs[0].filename;
        remove(path.c_str());
        s_convs.erase(s_convs.begin());
    }
    save_index();
}

static int count_exchanges(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return 0;
    int n = 0; char line[1024];
    while (fgets(line, sizeof(line), f)) n++;
    fclose(f);
    return n / 2;  // user+ai 各一行 = 1 exchange
}

static std::string escape_nl(const std::string& s) {
    std::string o; for (char c : s) { if (c == '\n') o += "\\n"; else if (c == '\\') o += "\\\\"; else o += c; }
    return o;
}
static std::string unescape_nl(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i+1 < s.size() && s[i+1] == 'n') { o += '\n'; i++; }
        else if (s[i] == '\\' && i+1 < s.size() && s[i+1] == '\\') { o += '\\'; i++; }
        else o += s[i];
    }
    return o;
}

static std::string load_conv_text(const std::string& path, std::string* out_summary = nullptr) {
    std::string all;
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return all;
    char line[1024];
    bool first = true;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len-1]=='\n'||line[len-1]=='\r')) line[--len]=0;
        if (first && strncmp(line, "SUMMARY|", 8) == 0) {
            if (out_summary) *out_summary = unescape_nl(line + 8);
            first = false;
            continue;
        }
        first = false;
        all += line; all += "\n";
    }
    fclose(f);
    return all;
}

static void save_conv_full();

static void save_message(const std::string& role, const std::string& text) {
    if (s_active_idx < 0 || s_active_idx >= (int)s_convs.size()) return;
    if (count_exchanges(s_convs[s_active_idx].filename) >= MAX_EXCHANGES) return;

    ensure_dir();
    FILE* f = fopen(s_convs[s_active_idx].filename.c_str(), "a");
    if (!f) return;
    fprintf(f, "%s|%s\n", role.c_str(), escape_nl(text).c_str());
    fclose(f);

    // 更新标题
    if (role == "user" && s_convs[s_active_idx].title.empty()) {
        s_convs[s_active_idx].title = text.substr(0, 20);
        save_index();
    }
}

/* 重写整个文件: SUMMARY行 + 所有消息 */
static void save_conv_full() {
    if (s_active_idx < 0 || s_active_idx >= (int)s_convs.size()) return;
    std::string path = s_convs[s_active_idx].filename;

    // 读取所有消息
    std::string all = load_conv_text(path);
    // 读取旧 summary (这次不读了, 用当前的)

    ensure_dir();
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return;
    // 写摘要
    if (!s_summary.empty())
        fprintf(f, "SUMMARY|%s\n", escape_nl(s_summary).c_str());
    // 写消息
    std::istringstream ss(all);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        fprintf(f, "%s\n", line.c_str());
    }
    fclose(f);
}

/* ============================================================================
 * 新建对话
 * ============================================================================ */
static void refresh_sidebar();
static void load_chat_history();

static void new_conversation() {
    if ((int)s_convs.size() >= MAX_CONV) return;
    ConvInfo ci;
    ci.id = gen_id();
    ci.filename = conv_path(ci.id);
    ci.title = "";
    s_convs.push_back(ci);
    s_active_idx = s_convs.size() - 1;
    save_index();
    refresh_sidebar();
}

static void delete_conversation(int idx) {
    if (idx < 0 || idx >= (int)s_convs.size()) return;
    remove(s_convs[idx].filename.c_str());
    s_convs.erase(s_convs.begin() + idx);
    if (s_active_idx == idx) s_active_idx = -1;
    else if (s_active_idx > idx) s_active_idx--;
    save_index();
    refresh_sidebar();
    load_chat_history();
}

/* ============================================================================
 * UI: 聊天区域
 * ============================================================================ */
static void add_message_bubble(const char* text, bool is_user) {
    if (!s_chat_area) return;

    lv_obj_t* row = lv_obj_create(s_chat_area);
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
    lv_obj_set_style_bg_color(bubble, is_user ? lv_color_hex(0x22C55E) : lv_color_hex(0x334155), 0);
    lv_obj_remove_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* lbl = lv_label_create(bubble);
    lv_label_set_text(lbl, text);
    lv_obj_set_width(lbl, BUBBLE_W_MAX - BUBBLE_PAD * 2);  // 限制宽度强制换行
    lv_obj_set_style_text_font(lbl, my_font(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xE0E8F0), 0);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);

    lv_obj_t* who = lv_label_create(row);
    lv_label_set_text(who, is_user ? "[我]" : "[顾问]");
    lv_obj_set_style_text_font(who, my_font(), 0);
    lv_obj_set_style_text_color(who, lv_color_hex(0x94A3B8), 0);
    if (!is_user) lv_obj_move_to_index(who, 0);
    else lv_obj_move_to_index(bubble, 0);

    lv_obj_scroll_to_view(bubble, LV_ANIM_ON);
}

static void clear_chat_area() {
    if (!s_chat_area) return;
    lv_obj_clean(s_chat_area);
}

static void load_chat_history() {
    clear_chat_area();
    if (s_active_idx < 0 || s_active_idx >= (int)s_convs.size()) {
        if (s_title_label) lv_label_set_text(s_title_label, "AI 健康顾问");
        s_summary.clear();
        return;
    }
    auto& ci = s_convs[s_active_idx];
    if (s_title_label) lv_label_set_text(s_title_label, ci.title.empty() ? "新对话" : ci.title.c_str());

    s_summary.clear();
    std::string all = load_conv_text(ci.filename, &s_summary);

    std::istringstream ss(all);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        char* sep = strchr(&line[0], '|');
        if (!sep) continue;
        *sep = 0;
        add_message_bubble(unescape_nl(sep + 1).c_str(), strcmp(line.c_str(), "user") == 0);
    }
    /* 滚到底部 */
    uint32_t n = lv_obj_get_child_cnt(s_chat_area);
    if (n > 0) lv_obj_scroll_to_view(lv_obj_get_child(s_chat_area, n - 1), LV_ANIM_OFF);
}

/* ============================================================================
 * UI: 侧边栏
 * ============================================================================ */
static void on_conv_click(lv_event_t* e) {
    int idx = (int)(long)lv_event_get_user_data(e);
    if (idx >= 0 && idx < (int)s_convs.size()) {
        s_active_idx = idx;
        load_chat_history();
    }
}

static void on_delete_conv(lv_event_t* e) {
    int idx = (int)(long)lv_event_get_user_data(e);
    delete_conversation(idx);
}

static void refresh_sidebar() {
    if (!s_sidebar_list) return;
    lv_obj_clean(s_sidebar_list);
    lv_obj_set_flex_flow(s_sidebar_list, LV_FLEX_FLOW_COLUMN);

    /* + 新建按钮 */
    lv_obj_t* add_btn = lv_button_create(s_sidebar_list);
    lv_obj_set_size(add_btn, SIDEBAR_W - 16, 36);
    lv_obj_set_style_bg_color(add_btn, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_radius(add_btn, 6, 0);
    lv_obj_t* add_lbl = lv_label_create(add_btn); lv_label_set_text(add_lbl, "+ 新对话");
    lv_obj_set_style_text_font(add_lbl, my_font(), 0);
    lv_obj_center(add_lbl);
    lv_obj_add_event_cb(add_btn, [](lv_event_t*) { new_conversation(); }, LV_EVENT_CLICKED, nullptr);

    /* 对话列表 */
    for (int i = (int)s_convs.size() - 1; i >= 0; i--) {
        auto& ci = s_convs[i];
        lv_obj_t* item = lv_obj_create(s_sidebar_list);
        lv_obj_set_size(item, SIDEBAR_W - 16, 48);
        lv_obj_set_style_bg_color(item, (i == s_active_idx) ? lv_color_hex(0x1E3A5F) : lv_color_hex(0x1A2332), 0);
        lv_obj_set_style_border_width(item, 0, 0);
        lv_obj_set_style_radius(item, 6, 0);
        lv_obj_set_style_pad_all(item, 6, 0);
        lv_obj_remove_flag(item, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(item, LV_OBJ_FLAG_CLICKABLE);

        /* 标题 */
        lv_obj_t* t = lv_label_create(item);
        lv_label_set_text(t, ci.title.empty() ? "(新对话)" : ci.title.c_str());
        lv_obj_set_style_text_font(t, my_font(), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(0xE0E8F0), 0);
        lv_obj_align(t, LV_ALIGN_CENTER, 0, 0);

        /* 点击加载 */
        lv_obj_add_event_cb(item, on_conv_click, LV_EVENT_CLICKED, (void*)(long)i);
    }
}

/* ============================================================================
 * 语音输入
 * ============================================================================ */
static lv_obj_t* s_voice_hint_ai = nullptr;

static void start_recording() {
    if (s_recording) return;
    s_recording = true;
    lv_obj_set_style_bg_color(s_voice_btn, lv_color_hex(0xEF4444), LV_STATE_DEFAULT);
    // 创建或显示语音提示
    if (!s_voice_hint_ai) {
        s_voice_hint_ai = lv_label_create(lv_layer_top());
        lv_obj_set_style_bg_color(s_voice_hint_ai, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_bg_opa(s_voice_hint_ai, LV_OPA_90, 0);
        lv_obj_set_style_pad_all(s_voice_hint_ai, 16, 0);
        lv_obj_set_style_radius(s_voice_hint_ai, 8, 0);
        lv_obj_set_style_text_font(s_voice_hint_ai, my_font(), 0);
        lv_obj_set_style_text_color(s_voice_hint_ai, lv_color_hex(0x22C55E), 0);
        lv_obj_center(s_voice_hint_ai);
    }
    lv_label_set_text(s_voice_hint_ai, "请说话...");
    lv_obj_remove_flag(s_voice_hint_ai, LV_OBJ_FLAG_HIDDEN);

    system("killall arecord 2>/dev/null");
    system("arecord -D plughw:0,0 -f S16_LE -r 16000 -c 2 /tmp/ai_health.wav -q &");
}

static void stop_recording_and_process();

static lv_obj_t* s_text_input  = nullptr;
static lv_obj_t* s_input_bar   = nullptr;
static lv_obj_t* s_pinyin_ime  = nullptr;
static lv_obj_t* s_keyboard    = nullptr;

/* 键盘显示/隐藏时移动输入栏 */
static void show_keyboard() {
    if (!s_keyboard || !s_input_bar) return;
    lv_obj_remove_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_keyboard);
    if (s_pinyin_ime) {
        lv_obj_remove_flag(s_pinyin_ime, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_pinyin_ime);
        lv_obj_t* cand = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
        if (cand) { lv_obj_remove_flag(cand, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(cand); }
    }
    lv_obj_set_y(s_input_bar, 600 - 56 - 240);
    /* 延迟设置按钮字体 (按钮是渲染时才创建的) */
    lv_timer_create([](lv_timer_t* t) {
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(s_keyboard); i++) {
            lv_obj_t* btn = lv_obj_get_child(s_keyboard, i);
            if (!btn) continue;
            lv_obj_set_style_text_font(btn, my_font(), 0);
            for (uint32_t j = 0; j < lv_obj_get_child_cnt(btn); j++)
                lv_obj_set_style_text_font(lv_obj_get_child(btn, j), my_font(), 0);
        }
        lv_timer_del(t);
    }, 200, nullptr);
}

static void hide_keyboard() {
    if (!s_keyboard || !s_input_bar) return;
    lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    if (s_pinyin_ime) {
        lv_obj_add_flag(s_pinyin_ime, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t* cand = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
        if (cand) lv_obj_add_flag(cand, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_y(s_input_bar, 600 - 60);
}

static void send_text_message() {
    if (!s_text_input) return;
    const char* text = lv_textarea_get_text(s_text_input);
    if (!text || !text[0]) return;
    printf("[健康顾问] 键盘输入: %s\n", text);

    if (s_active_idx < 0) new_conversation();
    add_message_bubble(text, true);
    save_message("user", text);

    if (g_ai_health_llm) {
        std::string t(text), sum_in = s_summary;
        g_ai_health_llm(t.c_str(), sum_in.c_str(),
            [](void*, const char* reply, const char* sum_out) {
                if (!reply || !reply[0]) return;
                struct CbData { std::string rep; std::string sum; };
                auto* d = new CbData{reply, sum_out ? sum_out : ""};
                lv_async_call([](void* data) {
                    auto* d = (CbData*)data;
                    add_message_bubble(d->rep.c_str(), false);
                    save_message("ai", d->rep);
                    if (!d->sum.empty()) s_summary = d->sum;
                    save_conv_full();
                    delete d;
                }, d);
            }, nullptr);
    }

    lv_textarea_set_text(s_text_input, "");
}

static lv_obj_t* create_input_bar(lv_obj_t* parent) {
    /* 底部输入栏 */
    lv_obj_t* bar = lv_obj_create(parent);
    lv_obj_set_size(bar, 1024 - SIDEBAR_W - 8, 56);
    lv_obj_set_pos(bar, SIDEBAR_W + 4, 600 - 60);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 4, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 文本输入 */
    s_text_input = lv_textarea_create(bar);
    lv_obj_set_size(s_text_input, 530, 44);
    lv_obj_set_style_text_font(s_text_input, my_font(), 0);
    lv_obj_set_style_bg_color(s_text_input, lv_color_hex(0x0D1B2A), 0);
    lv_obj_set_style_text_color(s_text_input, lv_color_hex(0xE0E8F0), 0);
    lv_obj_set_style_border_color(s_text_input, lv_color_hex(0x334155), 0);
    lv_textarea_set_placeholder_text(s_text_input, "输入健康问题...");

    /* ── 键盘 ── */
    s_keyboard = lv_keyboard_create(s_screen);
    lv_obj_set_size(s_keyboard, 800, 190);
    lv_obj_set_pos(s_keyboard, 100, 210);
    lv_obj_set_align(s_keyboard, LV_ALIGN_CENTER);
    lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(s_keyboard, s_text_input);


    /* Pinyin IME + 自定义大词库 */
    s_pinyin_ime = lv_ime_pinyin_create(s_screen);
    lv_ime_pinyin_set_keyboard(s_pinyin_ime, s_keyboard);
    lv_ime_pinyin_set_dict(s_pinyin_ime, g_pinyin_dict);
    lv_ime_pinyin_set_mode(s_pinyin_ime, LV_IME_PINYIN_MODE_K26);
    lv_obj_set_style_text_font(s_pinyin_ime, my_font(), 0);

    /* 候选面板 */
    lv_obj_t* cand = lv_ime_pinyin_get_cand_panel(s_pinyin_ime);
    lv_obj_set_style_text_font(cand, my_font(), 0);
    lv_obj_set_size(cand, 600, 44);
    lv_obj_set_pos(cand, 0, 90);
    lv_obj_set_align(cand, LV_ALIGN_CENTER);
    lv_obj_set_style_bg_color(cand, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(cand, LV_OPA_COVER, 0);
    /* 不隐藏, 先确认能看到 */

  
    /* 输入框事件 */
    lv_obj_add_event_cb(s_text_input, [](lv_event_t* e) {
        lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_CLICKED) {
            if (lv_obj_has_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN)) show_keyboard();
            else hide_keyboard();
        } else if (code == LV_EVENT_READY) {
            hide_keyboard();
            send_text_message();
        }
    }, LV_EVENT_ALL, nullptr);

    /* 发送按钮 */
    lv_obj_t* send_btn = lv_button_create(bar);
    lv_obj_set_size(send_btn, 48, 44);
    lv_obj_set_style_bg_color(send_btn, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_radius(send_btn, 8, 0);
    lv_obj_t* sl = lv_label_create(send_btn); lv_label_set_text(sl, "发送"); lv_obj_center(sl);
    lv_obj_set_style_text_font(sl, my_font(), 0);
    lv_obj_add_event_cb(send_btn, [](lv_event_t*) { hide_keyboard(); send_text_message(); }, LV_EVENT_CLICKED, nullptr);

    /* 语音按钮 (图片) */
    s_voice_btn = lv_imagebutton_create(bar);
    lv_imagebutton_set_src(s_voice_btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/voice.png", NULL);
    lv_imagebutton_set_src(s_voice_btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, "A:assets/voice.png", NULL);
    lv_obj_set_size(s_voice_btn, 48, 48);
    lv_obj_set_ext_click_area(s_voice_btn, 20);  // 扩大点击区域
    lv_obj_set_style_bg_opa(s_voice_btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);

    lv_obj_add_event_cb(s_voice_btn, [](lv_event_t*) { start_recording(); }, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(s_voice_btn, [](lv_event_t*) { stop_recording_and_process(); }, LV_EVENT_RELEASED, nullptr);

    s_input_bar = bar;
    return bar;
}

static void stop_recording_and_process() {
    if (!s_recording) return;
    s_recording = false;
    system("killall arecord 2>/dev/null");
    if (s_voice_hint_ai) {
        lv_label_set_text(s_voice_hint_ai, "识别中...");
        lv_obj_remove_flag(s_voice_hint_ai, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_style_bg_color(s_voice_btn, lv_color_hex(0x3B82F6), LV_STATE_DEFAULT);

    // 读 WAV
    FILE* f = fopen("/tmp/ai_health.wav", "rb");
    if (!f) { lv_obj_add_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN); return; }
    fseek(f, 44, SEEK_SET);
    std::vector<int16_t> pcm; int16_t s;
    while (fread(&s, 2, 1, f) == 1) pcm.push_back(s);
    fclose(f);
    if (pcm.size() < 16000) { lv_label_set_text(s_rec_hint, "太短"); return; }

    // 立体声取左 → float
    std::vector<float> audio(pcm.size() / 2);
    for (size_t i = 0; i < audio.size(); i++) audio[i] = pcm[i*2] / 32768.0f;

    // 调用 ASR 回调
    if (g_ai_health_asr) {
        // 需要分配堆内存防止悬垂
        auto* buf = new std::vector<float>(audio);
        g_ai_health_asr(buf->data(), buf->size(), 16000,
            [](void* ctx, const char* text) {
                delete (std::vector<float>*)ctx;
                if (!text || !text[0]) { lv_async_call([](void*){ if(s_voice_hint_ai) lv_obj_add_flag(s_voice_hint_ai,LV_OBJ_FLAG_HIDDEN); },nullptr); return; }
                // 隐藏语音提示
                lv_async_call([](void*){ if(s_voice_hint_ai) lv_obj_add_flag(s_voice_hint_ai,LV_OBJ_FLAG_HIDDEN); },nullptr);
                // 用户消息
                lv_async_call([](void* data) {
                    std::string* t = (std::string*)data;
                    if (s_active_idx < 0) new_conversation();
                    add_message_bubble(t->c_str(), true);
                    save_message("user", *t);
                    delete t;
                }, new std::string(text));

                // LLM 回调 (带摘要)
                if (g_ai_health_llm) {
                    std::string sum_in = s_summary;
                    g_ai_health_llm(text, sum_in.c_str(),
                        [](void* ctx2, const char* reply, const char* sum_out) {
                            if (!reply || !reply[0]) return;
                            struct CbData { std::string rep; std::string sum; };
                            auto* d = new CbData{reply, sum_out ? sum_out : ""};
                            lv_async_call([](void* data) {
                                auto* d = (CbData*)data;
                                add_message_bubble(d->rep.c_str(), false);
                                save_message("ai", d->rep);
                                if (!d->sum.empty()) s_summary = d->sum;
                                save_conv_full();
                                delete d;
                            }, d);
                        }, nullptr);
                }
            }, buf);
    }
}

/* ============================================================================
 * 主界面
 * ============================================================================ */
static lv_obj_t* s_delete_btn = nullptr;

lv_obj_t* ai_health_screen_create(void) {
    load_index();
    if (s_convs.empty()) { ConvInfo ci; ci.id = gen_id(); ci.filename = conv_path(ci.id);
                           s_convs.push_back(ci); s_active_idx = 0; save_index(); }

    s_screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x0D1B2A), 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏 */
    lv_obj_t* topbar = lv_obj_create(s_screen);
    lv_obj_set_size(topbar, lv_pct(100), 44);
    lv_obj_set_style_bg_color(topbar, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_style_pad_all(topbar, 8, 0);
    lv_obj_remove_flag(topbar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 返回 */
    lv_obj_t* back = lv_button_create(topbar); lv_obj_set_size(back, 64, 34);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x475569), 0); lv_obj_set_style_radius(back, 6, 0);
    lv_obj_t* bl = lv_label_create(back); lv_label_set_text(bl, "< 返回"); lv_obj_set_style_text_font(bl, my_font(), 0); lv_obj_center(bl);
    lv_obj_add_event_cb(back, [](lv_event_t*){ if(g_ai_health_on_leave)g_ai_health_on_leave(); lv_screen_load(ui_Screen1); }, LV_EVENT_CLICKED, nullptr);

    s_title_label = lv_label_create(topbar);
    lv_label_set_text(s_title_label, "AI 健康顾问");
    lv_obj_set_style_text_font(s_title_label, my_font(), 0);
    lv_obj_set_style_text_color(s_title_label, lv_color_hex(0xE0E8F0), 0);

    /* 删除按钮 */
    s_delete_btn = lv_button_create(topbar); lv_obj_set_size(s_delete_btn, 64, 34);
    lv_obj_set_style_bg_color(s_delete_btn, lv_color_hex(0xEF4444), 0); lv_obj_set_style_radius(s_delete_btn, 6, 0);
    lv_obj_t* dl = lv_label_create(s_delete_btn); lv_label_set_text(dl, "删除"); lv_obj_set_style_text_font(dl, my_font(), 0); lv_obj_center(dl);
    lv_obj_add_event_cb(s_delete_btn, [](lv_event_t*){
        if (s_active_idx >= 0) delete_conversation(s_active_idx);
    }, LV_EVENT_CLICKED, nullptr);

    /* 侧边栏 */
    s_sidebar = lv_obj_create(s_screen);
    lv_obj_set_size(s_sidebar, SIDEBAR_W, lv_pct(100));
    lv_obj_set_pos(s_sidebar, 0, 44);
    lv_obj_set_style_bg_color(s_sidebar, lv_color_hex(0x15202B), 0);
    lv_obj_set_style_border_width(s_sidebar, 0, 0);
    lv_obj_set_style_pad_all(s_sidebar, 4, 0);
    lv_obj_remove_flag(s_sidebar, LV_OBJ_FLAG_SCROLLABLE);

    /* 侧边栏可滚动列表 */
    s_sidebar_list = lv_obj_create(s_sidebar);
    lv_obj_set_size(s_sidebar_list, SIDEBAR_W - 8, lv_pct(100));
    lv_obj_set_style_bg_opa(s_sidebar_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_sidebar_list, 0, 0);
    lv_obj_set_style_pad_all(s_sidebar_list, 4, 0);
    lv_obj_set_flex_flow(s_sidebar_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_sidebar_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(s_sidebar_list, LV_OBJ_FLAG_SCROLLABLE);

    /* 聊天区域 */
    s_chat_area = lv_obj_create(s_screen);
    lv_obj_set_size(s_chat_area, 1024 - SIDEBAR_W, 600 - 44 - 64);
    lv_obj_set_pos(s_chat_area, SIDEBAR_W, 44);
    lv_obj_set_style_bg_opa(s_chat_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_chat_area, 0, 0);
    lv_obj_set_style_pad_all(s_chat_area, 8, 0);
    lv_obj_set_flex_flow(s_chat_area, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(s_chat_area, LV_OBJ_FLAG_SCROLLABLE);

    /* 录音提示 */
    s_rec_hint = lv_label_create(s_screen);
    lv_label_set_text(s_rec_hint, "");
    lv_obj_set_style_text_font(s_rec_hint, my_font(), 0);
    lv_obj_set_style_text_color(s_rec_hint, lv_color_hex(0xEF4444), 0);
    lv_obj_set_pos(s_rec_hint, SIDEBAR_W + 20, 600 - 120);
    lv_obj_add_flag(s_rec_hint, LV_OBJ_FLAG_HIDDEN);

    /* 底部输入栏 (文本+语音) */
    create_input_bar(s_screen);

    /* 加载活跃对话历史 */
    refresh_sidebar();
    load_chat_history();

    return s_screen;
}

void ai_health_screen_show(void) {
    if (!s_screen) s_screen = ai_health_screen_create();
    if (g_ai_health_on_enter) g_ai_health_on_enter();
    lv_screen_load(s_screen);
}

/* ============================================================================
 * 主页入口图标
 * ============================================================================ */
void ai_health_screen_create_entry_btn(void) {
    lv_obj_t* btn = lv_imagebutton_create(ui_Screen1);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, "A:assets/ai_health_icon.png", NULL);
    lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, "A:assets/ai_health_icon.png", NULL);
    lv_obj_set_size(btn, 64, 64);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    lv_obj_set_x(btn, 420); lv_obj_set_y(btn, 62);
    lv_obj_set_align(btn, LV_ALIGN_CENTER);
    lv_obj_add_event_cb(btn, [](lv_event_t*){ ai_health_screen_show(); }, LV_EVENT_CLICKED, nullptr);
}
