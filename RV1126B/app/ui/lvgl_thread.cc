/*UI消费者线程：从shared_data读取数据，调用LVGL更新界面*/
#include "lvgl_thread.h"
#include <opencv2/opencv.hpp>
#include "lvgl.h"
#include "common.h"
#include <iostream>
#include <thread>
#include <mutex>
#include "ai_thread.h"
#include "voice_detector.h"
#include "share_data.h"
#include "drink_detect.h"
#include "sedentary_detect.h"

lv_font_t* g_noto_20 = nullptr;
lv_obj_t *ui_sedentaryremind = nullptr;
#include "ble_health_client.h"
#include "health_screen.h"
#include "calibration_screen.h"
#include "ai_health_screen.h"
#include "voice_input.h"
#include "llm/conversation.h"
#include "asr/asr_client.h"
#include "wifi_manager.h"
#include "health_remind.h"
#include "llm/health_advisor.h"

static VoiceDetector voice_detector;

// Handle voice command from drink reminder
static void voice_command_handler(const std::string &text)
{
    if (text.empty())
        return;

    // Check for known commands
    bool dismiss = text.find("知道") != std::string::npos ||
                   text.find("好的") != std::string::npos ||
                   text.find("喝了") != std::string::npos ||
                   text.find("OK") != std::string::npos ||
                   text.find("好") != std::string::npos;

    bool snooze = text.find("等") != std::string::npos ||
                  text.find("稍后") != std::string::npos;

    bool skip = text.find("不") != std::string::npos ||
                text.find("跳") != std::string::npos;

    if (dismiss)
    {
        DrinkManager::instance().on_drink_detected();
    }
    else if (snooze)
    {
        DrinkManager::instance().on_wait_5min();
        lv_obj_add_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN);
    }
    else if (skip)
    {
        DrinkManager::instance().on_ignore();
        lv_obj_add_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN);
    }
}

// 绘制关键点的函数（从 ai_pose_data 中取数据）
void draw_pose_from_data(cv::Mat &frame, float keypoints[17][3], image_rect_t bbox)
{
    const float scale_x = 1024.0f / 640.0f; // = 1.6
    const float scale_y = 600.0f / 640.0f;  // = 0.9375

    // ★ 绘制人物边框
    cv::rectangle(frame,
        cv::Point((int)(bbox.left * scale_x), (int)(bbox.top * scale_y)),
        cv::Point((int)(bbox.right * scale_x), (int)(bbox.bottom * scale_y)),
        cv::Scalar(0, 0, 255), 2);

    // 骨骼连接关系（COCO格式）
    int skeleton[][2] = {
        {5, 6}, {5, 7}, {7, 9}, {6, 8}, {8, 10},
        {5, 11}, {11, 13}, {13, 15},
        {6, 12}, {12, 14}, {14, 16},
        {0, 5}, {0, 6}
    };

    // 绘制关键点 + 骨骼 (统一缩放)
    auto sc = [&](int idx) -> cv::Point {
        return cv::Point((int)(keypoints[idx][0] * scale_x),
                         (int)(keypoints[idx][1] * scale_y));
    };

    for (int i = 0; i < 17; i++) {
        if (keypoints[i][2] > 0.5f) {
            cv::Point p = sc(i);
            cv::circle(frame, p, 4, cv::Scalar(0, 255, 0), -1);
        }
    }

    for (auto &conn : skeleton) {
        if (keypoints[conn[0]][2] > 0.5f && keypoints[conn[1]][2] > 0.5f) {
            cv::line(frame, sc(conn[0]), sc(conn[1]), cv::Scalar(0, 255, 0), 2);
        }
    }
}

void draw_od_from_data(cv::Mat &frame, std::vector<yolov8_result> &result)
{
    // 缩放比例
    const float scale_x = 1024.0f / 640.0f; // = 1.6
    const float scale_y = 600.0f / 640.0f;  // = 0.9375

    for (const auto &item : result)
    {
        // 只绘制 ID 为 1 的目标（杯子）

        // 坐标缩放
        int x1 = (int)(item.box.left * scale_x);
        int y1 = (int)(item.box.top * scale_y);
        int x2 = (int)(item.box.right * scale_x);
        int y2 = (int)(item.box.bottom * scale_y);

        // 绘制矩形框（绿色，线宽 2）
        cv::rectangle(frame,
                      cv::Point(x1, y1),
                      cv::Point(x2, y2),
                      cv::Scalar(0, 255, 0),
                      2);

        // // 在框上方添加文字标签
        // std::string label = "cup";
        // int baseline;
        // cv::Size text_size = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);

        // cv::Point text_origin(x1, y1 - 5);

        // // 绘制文字背景
        // cv::rectangle(frame,
        //              text_origin,
        //              cv::Point(text_origin.x + text_size.width, text_origin.y - text_size.height - baseline),
        //              cv::Scalar(0, 0, 0),
        //              -1);

        // // 绘制文字
        // cv::putText(frame, label, text_origin, cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 255, 255), 1);
    }
}
/* ── 久坐监控画面 ── */
static void draw_sedentary_view(cv::Mat &frame) {
    if (frame.empty()) return;

    const float sx = 1024.0f / 640.0f;
    const float sy = 600.0f / 640.0f;

    YOLOv8_pose_result pose;
    shared_data.getPoseData(pose);
    bool has_person = !pose.result.empty() && pose.person_bbox.right > 0;

    SedentaryData sd = shared_data.getSedentaryData();
    std::string status;
    cv::Scalar color;

    if (has_person) {
        auto& bb = pose.person_bbox;
        cv::rectangle(frame,
            cv::Point((int)(bb.left * sx), (int)(bb.top * sy)),
            cv::Point((int)(bb.right * sx), (int)(bb.bottom * sy)),
            cv::Scalar(0, 255, 0), 2);

        // 有关键点 → 坐着, 否则站立
        if (pose.result[0].keypoints[0][2] > 0.4f) {
            status = "SIT " + std::to_string(sd.current_sit_min) + "m";
            color  = cv::Scalar(0, 255, 0);
        } 
    } else {
        status = "AWAY";
        color  = cv::Scalar(0, 0, 255);
    }

    cv::Rect banner(frame.cols - 200, 10, 190, 36);
    cv::rectangle(frame, banner, cv::Scalar(0, 0, 0), -1);
    cv::rectangle(frame, banner, color, 2);
    cv::putText(frame, status, cv::Point(frame.cols - 190, 36), cv::FONT_HERSHEY_SIMPLEX, 0.8, color, 2);
}

void camera_show(void)
{
    static lv_timer_t *timer;

    if (timer == nullptr)
    {
        timer = lv_timer_create([](lv_timer_t *)
                                {cv::Mat frame;
                                    switch (shared_data.which_camera_to_show())
                                    {
                                    case 1:{
                                    YOLOv8_od_result current_data;
                                    shared_data.getOdData(current_data);
                                    shared_data.getOdFrame(frame);
                                    draw_od_from_data(frame, current_data.result);}
                                        break;
                                    case 2:{
                                    YOLOv8_pose_result current_data;
                                    shared_data.getPoseData(current_data);
                                    shared_data.getPoseFrame(frame);
                                    if (!current_data.result.empty())
                                        draw_pose_from_data(frame, current_data.result[0].keypoints, current_data.person_bbox);}
                                        break;
                                    case 3:{
                                    shared_data.getPoseFrame(frame);
                                    if (!frame.empty()) draw_sedentary_view(frame);}
                                        break;
                                    default:
                                        break;
                                    }
                                    if (!frame.empty())
                                    {
                                        ui_camera_show.ui_camera_show(frame);
                                    } },
                                60, nullptr);
    }
    else
    {
        timer = nullptr;
    }
}

/* ── 弱函数强定义: lvgl_manager.cc 中按钮的回调 ── */
extern "C" void UI_OPEN_Health(void)
{
    health_screen_show();
}

void ui_Bootdataload(void) // ui上电数据填充
{
    /* ── 喝水/久坐提醒设置 (通过 new setting_screen) ── */
    extern lv_obj_t* g_set_drink_switch;
    extern lv_obj_t* g_set_drink_interval;
    {
        DrinkingData dd = shared_data.Drink_getData();
        if (g_set_drink_switch) {
            if (dd.remind_enabled) lv_obj_add_state(g_set_drink_switch, LV_STATE_CHECKED);
            lv_obj_add_event_cb(g_set_drink_switch, [](lv_event_t* e){
                if (lv_obj_has_state((lv_obj_t*)lv_event_get_target(e), LV_STATE_CHECKED)) DrinkManager::instance().enable();
                else DrinkManager::instance().disable();
            }, LV_EVENT_VALUE_CHANGED, nullptr);
        }
        if (g_set_drink_interval) {
            lv_dropdown_set_selected(g_set_drink_interval, dd.interval_option);
            lv_obj_add_event_cb(g_set_drink_interval, [](lv_event_t* e){
                DrinkManager::instance().set_interval(lv_dropdown_get_selected(g_set_drink_interval));
            }, LV_EVENT_VALUE_CHANGED, nullptr);
        }
    }

    /* ── 久坐提醒设置 (通过 SharedData) ── */
    extern lv_obj_t* g_set_sed_switch;
    extern lv_obj_t* g_set_sed_interval;
    {
        auto sd = shared_data.getSedentaryData();
        if (g_set_sed_switch) {
            if (sd.remind_enabled) lv_obj_add_state(g_set_sed_switch, LV_STATE_CHECKED);
            lv_obj_add_event_cb(g_set_sed_switch, [](lv_event_t* e){
                shared_data.setSedentaryEnabled(lv_obj_has_state(g_set_sed_switch, LV_STATE_CHECKED));
            }, LV_EVENT_VALUE_CHANGED, nullptr);
        }
        if (g_set_sed_interval) {
            lv_dropdown_set_selected(g_set_sed_interval, sd.interval_option);
            lv_obj_add_event_cb(g_set_sed_interval, [](lv_event_t* e){
                shared_data.setSedentaryInterval(lv_dropdown_get_selected(g_set_sed_interval));
            }, LV_EVENT_VALUE_CHANGED, nullptr);
        }
    }

    /* ── 电量查询定时器 (每60秒) ── */
    lv_timer_create([](lv_timer_t *)
                    { BleHealthClient::instance().cmd_batt_voltage(); }, 60000, nullptr);

    /* ── 加载运行时字体 (noto_24.bin, 支持中文+符号) ── */
    g_noto_20 = lv_binfont_create("A:assets/font/noto_20.bin");
    printf("[font] noto_24 %s\n", g_noto_20 ? "ok" : "FAIL");

    /* ── 久坐提醒 UI (类比 ui_drinkremind, 背景图+按钮) ── */
    ui_sedentaryremind = lv_obj_create(ui_Screen1);
    lv_obj_set_size(ui_sedentaryremind, lv_pct(100), lv_pct(100));
    lv_obj_set_align(ui_sedentaryremind, LV_ALIGN_CENTER);
    lv_obj_add_flag(ui_sedentaryremind, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(ui_sedentaryremind, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(ui_sedentaryremind, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ui_sedentaryremind, 0, 0);
    lv_obj_set_style_pad_all(ui_sedentaryremind, 0, 0);

    /* 背景图 */
    lv_obj_t *sed_bg = lv_image_create(ui_sedentaryremind);
    lv_image_set_src(sed_bg, "A:assets/sedentary_remind.png");
    lv_obj_set_width(sed_bg, LV_SIZE_CONTENT);
    lv_obj_set_height(sed_bg, LV_SIZE_CONTENT);
    lv_obj_set_align(sed_bg, LV_ALIGN_CENTER);
    lv_obj_add_flag(sed_bg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(sed_bg, LV_OBJ_FLAG_SCROLLABLE);

    /* 推迟5分钟按钮 */
    lv_obj_t *sed_btn_snooze = lv_button_create(ui_sedentaryremind);
    lv_obj_set_size(sed_btn_snooze, 140, 50);
    lv_obj_set_style_bg_color(sed_btn_snooze, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_radius(sed_btn_snooze, 10, 0);
    lv_obj_align(sed_btn_snooze, LV_ALIGN_CENTER, -80, 100);
    lv_obj_t *sed_lbl_snooze = lv_label_create(sed_btn_snooze);
    lv_label_set_text(sed_lbl_snooze, "推迟5分钟");
    lv_obj_set_style_text_font(sed_lbl_snooze, &ui_font_Font1, 0);
    lv_obj_center(sed_lbl_snooze);
    lv_obj_add_event_cb(sed_btn_snooze, [](lv_event_t *)
                        {
        SedentaryManager::instance().on_snooze();
        lv_obj_add_flag(ui_sedentaryremind, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_parent(ui_sedentaryremind, lv_scr_act()); }, LV_EVENT_CLICKED, nullptr);

    /* 忽略按钮 */
    lv_obj_t *sed_btn_ignore = lv_button_create(ui_sedentaryremind);
    lv_obj_set_size(sed_btn_ignore, 140, 50);
    lv_obj_set_style_bg_color(sed_btn_ignore, lv_color_hex(0x475569), 0);
    lv_obj_set_style_radius(sed_btn_ignore, 10, 0);
    lv_obj_align(sed_btn_ignore, LV_ALIGN_CENTER, 80, 100);
    lv_obj_t *sed_lbl_ignore = lv_label_create(sed_btn_ignore);
    lv_label_set_text(sed_lbl_ignore, "忽略");
    lv_obj_set_style_text_font(sed_lbl_ignore, &ui_font_Font1, 0);
    lv_obj_center(sed_lbl_ignore);
    lv_obj_add_event_cb(sed_btn_ignore, [](lv_event_t *)
                        {
        SedentaryManager::instance().on_ignore();
        lv_obj_add_flag(ui_sedentaryremind, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_parent(ui_sedentaryremind, lv_scr_act()); }, LV_EVENT_CLICKED, nullptr);

    /* ── 语音输入按钮 (底部中间) ── */
    voice_input_create_entry_btn();
}

void Ui_Drink_remind_action(EventType eventype)
{
    HealthRemindManager::instance().add("drink", "喝水提醒：该喝水了！", 10);
    // 1. 播放视频（静音, sync=false 全速输出）
    pid_t pid_video = fork();
    if (pid_video == 0)
    {
        execlp("gst-launch-1.0", "gst-launch-1.0",
               "filesrc", "location=/home/elf/rv1126B/app_studing/install/assets/gif/drink_remind.mp4",
               "!", "qtdemux", "!", "h264parse", "!", "mppvideodec",
               "!", "videoconvert", "!", "videoscale",
               "!", "video/x-raw,width=1024,height=600,framerate=30/1",
               "!", "kmssink", "render-rectangle=<0,0,1024,600>", "sync=true", "async=false",
               NULL);
        exit(0);
    }

    // 2. 播放 WAV 音频（独立进程）
    pid_t pid_audio = fork();
    if (pid_audio == 0)
    {
        execlp("aplay", "aplay", "-D", "plughw:0,0",
               "/home/elf/rv1126B/app_studing/install/assets/gif/drink_remind.wav", NULL);
        exit(0);
    }

    // 3. 父进程：UI 逻辑 — 提到最顶层再显示
    lv_async_call([](void *data)
                  {
        lv_obj_set_parent(ui_drinkremind, lv_layer_top());
        lv_obj_remove_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN); }, nullptr);

    voice_detector.stopListening();
    voice_detector.startListening(voice_command_handler);
}
static void drinked_success_img_delete_cb(lv_timer_t *t)
{
    lv_obj_del((lv_obj_t *)lv_timer_get_user_data(t));
}

void Ui_Drinked_action(EventType eventype)
{
    HealthRemindManager::instance().remove("drink");
    // 1. 停止提醒视频
    system("killall gst-launch-1.0 2>/dev/null");

    // 2. 关闭语音检测
    voice_detector.stopListening();

    // 3. 隐藏提醒UI、显示成功图片
    lv_async_call([](void *data)
                  {
                      lv_obj_add_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN);
                      lv_obj_set_parent(ui_drinkremind, lv_scr_act());  // 移回屏幕层

                      lv_obj_t *img = lv_img_create(lv_layer_top());
                      lv_img_set_src(img, "A:assets/drinked_success.png");
                      lv_obj_set_size(img, 450, 510);
                      lv_obj_center(img);

                      lv_timer_t *timer = lv_timer_create(drinked_success_img_delete_cb, 5000, img);
                      lv_timer_set_repeat_count(timer, 1); },
                  nullptr);
}
// ==================== 久坐提醒 UI 动作 ====================

void Ui_Sedentary_remind_action(EventType)
{
    HealthRemindManager::instance().add("sit", "久坐提醒：该起来活动了！", 5);
    /* 播放视频 */
    // 1. 播放视频（静音, sync=false 全速输出）
    pid_t pid_video = fork();
    if (pid_video == 0)
    {
        execlp("gst-launch-1.0", "gst-launch-1.0",
               "filesrc", "location=/home/elf/rv1126B/app_studing/install/assets/gif/sedentary_remind.mp4",
               "!", "qtdemux", "!", "h264parse", "!", "mppvideodec",
               "!", "videoconvert", "!", "videoscale",
               "!", "video/x-raw,width=1024,height=600,framerate=30/1",
               "!", "kmssink", "render-rectangle=<0,0,1024,600>", "sync=true", "async=false",
               NULL);
        exit(0);
    }
    // 2. 播放 WAV 音频（独立进程）
    pid_t pid_audio = fork();
    if (pid_audio == 0)
    {
        execlp("aplay", "aplay", "-D", "plughw:0,0",
               "/home/elf/rv1126B/app_studing/install/assets/gif/sedentary_remind.wav", NULL);
        exit(0);
    }

    // /* 显示久坐提醒 UI (提到最顶层) */
    lv_async_call([](void *)
                  {
        lv_obj_set_parent(ui_sedentaryremind, lv_layer_top());
        lv_obj_remove_flag(ui_sedentaryremind, LV_OBJ_FLAG_HIDDEN); }, nullptr);

    voice_detector.stopListening();
}

static void stand_success_label_delete_cb(lv_timer_t *t)
{
    lv_obj_del((lv_obj_t *)lv_timer_get_user_data(t));
}

void Ui_Sedentary_stand_action(EventType)
{
    HealthRemindManager::instance().remove("sit");
    /* 停止提醒视频 */
    system("killall gst-launch-1.0 2>/dev/null");

    /* 关闭语音检测 */
    voice_detector.stopListening();

    /* 隐藏久坐提醒 UI */
    lv_async_call([](void *)
                  {
        lv_obj_add_flag(ui_sedentaryremind, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_parent(ui_sedentaryremind, lv_scr_act()); }, nullptr);

    /* 显示站立成功提示 */
    lv_async_call([](void *)
                  {
        lv_obj_t* label = lv_label_create(lv_layer_top());
        lv_label_set_text(label, "已起身活动！\n久坐计时已重置");
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(0x22C55E), 0);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_color(label, lv_color_hex(0x1A1A2E), 0);
        lv_obj_set_style_bg_opa(label, LV_OPA_90, 0);
        lv_obj_set_style_radius(label, 12, 0);
        lv_obj_set_style_pad_all(label, 20, 0);
        lv_obj_set_size(label, 300, 120);
        lv_obj_center(label);

        lv_timer_t* t = lv_timer_create(stand_success_label_delete_cb, 4000, label);
        lv_timer_set_repeat_count(t, 1); }, nullptr);
}

// ==================== UI 事件处理 ====================

void ui_event_process(void)
{

    Event_bus.subscribe(EventType::UI_DRINKED, Ui_Drinked_action);
    Event_bus.subscribe(EventType::UI_DRINK_REMIND, Ui_Drink_remind_action);
    Event_bus.subscribe(EventType::UI_SEDENTARY_REMIND, Ui_Sedentary_remind_action);
    Event_bus.subscribe(EventType::UI_SEDENTARY_STAND, Ui_Sedentary_stand_action);

    while (1)
    {
        EventType msg = ui_event_queue.pop();

        switch (msg)
        {
        case EventType::UI_DRINKED:
            Event_bus.publish(EventType::UI_DRINKED);
            break;
        case EventType::UI_DRINK_REMIND:
            Event_bus.publish(EventType::UI_DRINK_REMIND);
            break;
        case EventType::UI_SEDENTARY_REMIND:
            Event_bus.publish(EventType::UI_SEDENTARY_REMIND);
            break;
        case EventType::UI_SEDENTARY_STAND:
            Event_bus.publish(EventType::UI_SEDENTARY_STAND);
            break;
        }
    }
}
void ui_timer_callback(void)
{

    static bool first = true;
    char time_str1[16];
    char time_str2[30];
    tm t;
    shared_data.time_getcurrent(t);
    snprintf(time_str1, 16, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
    if ((t.tm_hour == 0 && t.tm_min == 0 && t.tm_sec == 0) || first)
    {
        first = false;
        const char *weekdays_cn[] = {"日", "一", "二", "三", "四", "五", "六"};
        snprintf(time_str2, 30, "%04d年%02d月%02d日  星期%s", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, weekdays_cn[t.tm_wday]);
        lv_label_set_text(ui_TimeLabel2, time_str2);
    }
    // 2. 更新UI标签上的文字
    lv_label_set_text(ui_TimeLabel1, time_str1);

    // 3. 喝水/久坐状态标签
    {
        auto& dm = DrinkManager::instance();
        time_t now = time(nullptr);
        int64_t last = dm.last_drink_time();
        int drink_elapsed = last ? (int)(now - last) / 60 : 0;
        char buf[64];
        if (last == 0) snprintf(buf, sizeof(buf), "未喝水：--");
        else if (drink_elapsed < 60) snprintf(buf, sizeof(buf), "未喝水：%d分钟", drink_elapsed);
        else snprintf(buf, sizeof(buf), "未喝水：%d小时%d分钟", drink_elapsed/60, drink_elapsed%60);
        lv_label_set_text(ui_cupLable, buf);

        SedentaryData sd = shared_data.getSedentaryData();
        if (sd.current_sit_min > 0)
            snprintf(buf, sizeof(buf), "久坐：%d分钟", sd.current_sit_min);
        else
            snprintf(buf, sizeof(buf), "久坐：0分钟");
        lv_label_set_text(ui_longsittingLabel, buf);

        // 4. 健康播报由 Ui_Xxx_remind_action 触发
    }
}
void lvgl_app(void)
{

    lvgl_module_register_pose_callback(camera_show);
    lvgl_demo_init();

    /* ── BLE 数据回调 → 转发到健康监测界面 ── */
    BleHealthClient::instance().set_data_callback(
        [](const std::string &data)
        {
            printf("[BLE] ← %s\n", data.c_str());
            health_screen_on_data(data.c_str());
        });

    /* ── BLE 状态回调 ── */
    BleHealthClient::instance().set_state_callback(
        [](BleState s)
        {
            health_screen_on_ble_state(s == BleState::READY);
        });

    /* ── 健康界面 BLE 命令回调 ── */
    g_health_cb_start_collect = []
    { BleHealthClient::instance().cmd_start_collect(); };
    g_health_cb_stop_collect = []
    { BleHealthClient::instance().cmd_stop_collect(); };
    g_health_cb_bp_measure = []
    { BleHealthClient::instance().cmd_bp_measure(); };
    g_health_cb_batt_query = []
    { BleHealthClient::instance().cmd_batt_voltage(); };

    /* ── 校准界面回调 ── */
    g_calib_active_cb = [](bool active)
    {
        shared_data.setCalibPreviewActive(active);
    };
    g_calib_frame_cb = [](void **data, int *w, int *h) -> bool
    {
        static cv::Mat s_frame;
        if (!shared_data.getCalibFrame(s_frame) || s_frame.empty())
            return false;
        *data = s_frame.data;
        *w = s_frame.cols;
        *h = s_frame.rows;
        return true;
    };
    g_calib_ctrl_cb = [](bool start)
    {
        if (start)
        {
            AI_Scheduler.task_stop("od_model");                                           /* 停止OD */
            AI_Scheduler.set_task_interval("pose_model", std::chrono::milliseconds(300)); /* 加速pose */
        }
        else
        {
            AI_Scheduler.set_task_interval("od_model", std::chrono::milliseconds(def_od_mode_interval));
            AI_Scheduler.set_task_interval("pose_model", std::chrono::milliseconds(def_pose_mode_interval));
            AI_Scheduler.task_start_now("od_model");
        }
    };
    g_calib_pose_cb = [](void *kp_out, int *bbox_out) -> bool
    {
        YOLOv8_pose_result pose;
        if (!shared_data.getPoseData(pose) || pose.result.empty())
            return false;
        memcpy(kp_out, pose.result[0].keypoints, 17 * 3 * sizeof(float));
        bbox_out[0] = pose.result[0].box.left;
        bbox_out[1] = pose.result[0].box.top;
        bbox_out[2] = pose.result[0].box.right;
        bbox_out[3] = pose.result[0].box.bottom;
        return true;
    };
    g_calib_save_cb = [](const void *data)
    {
        const PostureCalibData *c = (const PostureCalibData *)data;
        shared_data.setPostureCalib(*c);
        shared_data.postureCalibSave();
    };

    /* ── AI 健康顾问回调 (逻辑在 health_advisor.cc) ── */
    g_ai_health_asr = [](const float* pcm, int samples, int rate,
                          void (*cb)(void*, const char*), void* ctx) {
        std::vector<float> audio(pcm, pcm + samples);
        bool wifi = !my_wifi.getCurrentSSID().empty();
        if (wifi) {
            AsrClient::instance().recognize_pcm(audio, rate,
                [audio, cb, ctx](bool ok, const std::string& text) {
                    if (ok && !text.empty()) cb(ctx, text.c_str());
                    else {
                        auto& m = AIModelManager::getInstance();
                        std::string r = m.Whisper_Run(audio, true);
                        cb(ctx, r.empty() ? nullptr : r.c_str());
                    }
                });
        } else {
            auto& m = AIModelManager::getInstance();
            std::string r = m.Whisper_Run(audio, true);
            cb(ctx, r.empty() ? nullptr : r.c_str());
        }
    };

    g_ai_health_llm = [](const char* user_text, const char* summary_in,
                          void (*cb)(void*, const char*, const char*), void* ctx) {
        HealthAdvisor::instance().ask(user_text,
            [cb, ctx](bool ok, const std::string& reply) {
                cb(ctx, (ok && !reply.empty()) ? reply.c_str() : nullptr, "");
            });
    };

    /* ── 进入/离开健康顾问时隐藏/显示闲聊图标 ── */
    g_ai_health_on_enter = []{ voice_input_hide_btn(); };
    g_ai_health_on_leave = []{ voice_input_show_btn(); };

    g_health_cb_stop_bp = []
    { BleHealthClient::instance().cmd_stop_bp_measure(); };

    /* BLE 状态查询回调 */
    g_health_cb_is_ble_ok = []
    { return BleHealthClient::instance().is_ready(); };

    /* 注册 BLE 命令应答回调 */
    BleHealthClient::instance().set_resp_callback(health_screen_on_resp);

    std::thread ui_event_thread(ui_event_process);
    ui_event_thread.detach();

    ui_Bootdataload();

    /*Handle LVGL tasks*/
    int ui_cnt = 0;
    while (1)
    {
        lv_timer_handler();
        usleep(20000);
    }
}

void UI_Delay_drink_remind(void)
{
    HealthRemindManager::instance().remove("drink");
    lv_obj_add_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN);
    DrinkManager::instance().on_wait_5min();
}
void UI_Ignore_drink_remind(void)
{
    HealthRemindManager::instance().remove("drink");
    lv_obj_add_flag(ui_drinkremind, LV_OBJ_FLAG_HIDDEN);
    DrinkManager::instance().on_ignore();
}

void UI_OPEN_Drinker(void)
{
    DrinkManager::instance().enable();
}

void UI_CLOSE_Drinker(void)
{
    DrinkManager::instance().disable();
}

void UI_Drink_interval_changed(int option)
{
    DrinkManager::instance().set_interval(option);
}