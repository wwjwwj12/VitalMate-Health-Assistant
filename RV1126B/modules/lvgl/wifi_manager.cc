#include "lvgl_manager.h"
#include "wifi_manager.h"
#include <iostream>
#include <sstream>
#include <array>
#include <algorithm>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstring>

/***********************************************/
/****************** WiFiManager 实现 ************/
/***********************************************/

std::string WiFiManager::execCommand(const char *cmd)
{
    std::array<char, 128> buffer;
    std::string result;
    std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(cmd, "r"), pclose);
    if (!pipe) {
        throw std::runtime_error("popen() failed!");
    }
    while (fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
        result += buffer.data();
    }
    return result;
}

std::vector<WiFiNetwork> WiFiManager::scanNetworks()
{
    std::vector<WiFiNetwork> networks;
    system("nmcli device wifi rescan 2>/dev/null");

    std::string cmd = "nmcli --terse --fields SSID,SECURITY,SIGNAL device wifi list 2>/dev/null";
    std::string output = execCommand(cmd.c_str());

    std::istringstream iss(output);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;

        size_t firstColon  = line.find(':');
        size_t secondColon = line.find(':', firstColon + 1);

        if (firstColon != std::string::npos && secondColon != std::string::npos) {
            WiFiNetwork net;
            net.ssid     = line.substr(0, firstColon);
            net.security = line.substr(firstColon + 1, secondColon - firstColon - 1);

            std::string signalStr = line.substr(secondColon + 1);
            net.signal = signalStr.empty() ? 0 : std::stoi(signalStr);

            if (net.security == "--") net.security = "无密码";

            if (!net.ssid.empty()) {
                bool duplicate = false;
                for (const auto &existing : networks) {
                    if (existing.ssid == net.ssid) { duplicate = true; break; }
                }
                if (!duplicate) networks.push_back(net);
            }
        }
    }

    std::sort(networks.begin(), networks.end(),
              [](const WiFiNetwork &a, const WiFiNetwork &b) { return a.signal > b.signal; });
    return networks;
}

bool WiFiManager::connect(const std::string &ssid, const std::string &password)
{
    std::string cmd;
    if (password.empty())
        cmd = "nmcli device wifi connect \"" + ssid + "\" 2>/dev/null";
    else
        cmd = "nmcli device wifi connect \"" + ssid + "\" password \"" + password + "\" 2>/dev/null";

    int result = system(cmd.c_str());
    if (result == 0) {
        std::cout << "成功连接到: " << ssid << std::endl;
        return true;
    } else {
        std::cerr << "连接失败: " << ssid << std::endl;
        return false;
    }
}

bool WiFiManager::disconnect()
{
    std::string cmd = "nmcli device disconnect p2p0";
    return system(cmd.c_str()) == 0;
}

std::string WiFiManager::getCurrentSSID()
{
    std::string cmd = "nmcli -t -f active,ssid dev wifi | grep '^yes' | cut -d':' -f2 2>/dev/null";
    std::string result = execCommand(cmd.c_str());
    result.erase(std::remove(result.begin(), result.end(), '\n'), result.end());
    return result;
}

WiFiManager my_wifi;

/***********************************************/
/****************** WiFi UI 事件 ****************/
/***********************************************/
const char *ui_img_wifi = "A:assets/wifi.png";

static void wifi_connect_lv_async(void *data)
{
    int success_value = (int)(long)data;
    bool success = (success_value != 0);

    if (success) {
        _ui_flag_modify(ui_wifiSpinner, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
        lv_label_set_text(ui_Label7, "连接成功!");
        _ui_flag_modify(ui_WifiHintPanel, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);

        lv_timer_t *timer = lv_timer_create([](lv_timer_t *t) {
            _ui_flag_modify(ui_WifiHintPanel, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            lv_timer_del(t);
        }, 2000, NULL);
        lv_timer_set_repeat_count(timer, 1);

        /* WiFi 优先级设为 100 (高于有线) */
        system("UUID=$(nmcli -t -f UUID,DEVICE connection show 2>/dev/null | "
               "grep ':p2p0$' | cut -d: -f1); "
               "[ -n \"$UUID\" ] && nmcli connection modify \"$UUID\" ipv4.route-metric 100");

        /* 同步系统时间 */
        system("curl -s --connect-timeout 3 http://worldtimeapi.org/api/timezone/Asia/Shanghai | "
               "grep -o '\"unixtime\":[0-9]*' | head -1 | grep -o '[0-9]*' | "
               "xargs -r -I{} date -s @{} > /tmp/time_sync.log 2>&1 &");

        lv_image_set_src(ui_wifiImage, ui_img_wifi);
    } else {
        _ui_flag_modify(ui_wifiSpinner, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
        lv_label_set_text(ui_Label7, "连接失败!");
        _ui_flag_modify(ui_WifiHintPanel, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);

        lv_timer_t *timer = lv_timer_create([](lv_timer_t *t) {
            _ui_flag_modify(ui_WifiHintPanel, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            lv_timer_del(t);
        }, 2000, NULL);
        lv_timer_set_repeat_count(timer, 1);
    }
}

void UI_WIFI_Searching(void)
{
    _ui_flag_modify(ui_wifiSpinner, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);

    std::thread wifi_thread([]() {
        std::vector<WiFiNetwork> networks = my_wifi.scanNetworks();
        std::string wifi_list;
        for (size_t i = 0; i < networks.size(); i++) {
            wifi_list += networks[i].ssid;
            wifi_list += '\n';
        }

        std::string *wifi_list_str = new std::string(wifi_list);
        lv_async_call([](void *data) {
            std::string *wifi_list_ptr = static_cast<std::string *>(data);
            lv_roller_set_options(ui_Roller2, wifi_list_ptr->c_str(), LV_ROLLER_MODE_NORMAL);
            _ui_flag_modify(ui_wifiSpinner, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            delete wifi_list_ptr;
        }, wifi_list_str);
    });
    wifi_thread.detach();
}

void UI_OPENWIFI(void)
{
    lv_obj_clear_state(ui_Roller2, LV_STATE_DISABLED);
    lv_obj_clear_state(ui_Button1, LV_STATE_DISABLED);
    lv_obj_clear_state(ui_Button4, LV_STATE_DISABLED);
    lv_obj_clear_state(ui_WifiTextArea, LV_STATE_DISABLED);
    UI_WIFI_Searching();
}

void UI_CLOSEWIFI(void)
{
    if (my_wifi.disconnect()) {
        std::cerr << "断开连接: " << std::endl;
    }
    lv_obj_add_state(ui_Roller2, LV_STATE_DISABLED);
    lv_obj_add_state(ui_Button1, LV_STATE_DISABLED);
    lv_obj_add_state(ui_Button4, LV_STATE_DISABLED);
    lv_obj_add_state(ui_WifiTextArea, LV_STATE_DISABLED);
}

void UI_WIFI_Connection(void)
{
    if (strcmp(lv_label_get_text(ui_Label6), "断开") == 0) {
        my_wifi.disconnect();
        return;
    }

    char this_ssid[128];
    _ui_flag_modify(ui_wifiSpinner, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
    lv_roller_get_selected_str(ui_Roller2, this_ssid, sizeof(this_ssid));

    std::string ssid = this_ssid;
    std::string password = lv_textarea_get_text(ui_WifiTextArea);

    std::thread wifi_thread([ssid, password]() {
        bool success = my_wifi.connect(ssid.c_str(), password.c_str());
        lv_async_call(wifi_connect_lv_async, (void *)(long)success);
    });
    wifi_thread.detach();
}

void Detect_connect_state(void)
{
    static bool last_status = false, first = true;

    while (true) {
        std::string CurrentSSID = my_wifi.getCurrentSSID();
        bool current_status = CurrentSSID.empty();

        if (current_status != last_status || first) {
            last_status = current_status;
            first = false;
            lv_async_call([](void *data) {
                std::string *ssid = (std::string *)data;
                if (ssid->empty()) {
                    lv_image_set_src(ui_wifiImage, ui_img_1757177593);
                    lv_label_set_text(ui_Label9, "未连接");
                    lv_label_set_text(ui_Label6, "连接");
                } else {
                    lv_image_set_src(ui_wifiImage, ui_img_wifi);
                    std::string test;
                    test += *ssid;
                    test += "  已连接";
                    lv_label_set_text(ui_Label9, test.c_str());
                    lv_label_set_text(ui_Label6, "断开");

                    /* 后台同步时间 (限频: 每10分钟最多一次) */
                    static time_t last_sync = 0;
                    time_t now = time(nullptr);
                    if (now - last_sync > 600) {
                        last_sync = now;
                        system("busybox ntpd -q -p pool.ntp.org > /tmp/time_sync.log 2>&1 &");
                    }
                }
                delete ssid;
            }, new std::string(CurrentSSID));
        }
        std::this_thread::sleep_for(std::chrono::seconds(3));
    }
}
