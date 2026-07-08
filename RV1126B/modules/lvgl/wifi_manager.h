#ifndef _WIFI_MANAGER_H_
#define _WIFI_MANAGER_H_

#include <string>
#include <vector>

struct WiFiNetwork {
    std::string ssid;
    std::string security;
    int signal;
};

class WiFiManager {
public:
    std::vector<WiFiNetwork> scanNetworks();
    bool connect(const std::string &ssid, const std::string &password = "");
    bool disconnect();
    std::string getCurrentSSID();

private:
    std::string execCommand(const char *cmd);
};

extern WiFiManager my_wifi;

// WiFi UI 事件响应
void UI_WIFI_Searching(void);
void UI_OPENWIFI(void);
void UI_CLOSEWIFI(void);
void UI_WIFI_Connection(void);
void Detect_connect_state(void);

#endif
