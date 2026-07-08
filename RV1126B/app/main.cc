#include <iostream>
#include <thread>
#include <chrono>
#include "ai_thread.h"
#include "lvgl_thread.h"
#include "drink_detect.h"
#include "sedentary_detect.h"
#include "main.h"
#include "ble_health_client.h"
#include "llm/health_advisor.h"

TaskScheduler AI_Scheduler;
SharedData& shared_data = SharedData::getInstance();
BlockingQueue<EventType> ai_event_queue;
BlockingQueue<EventType> ui_event_queue;
BlockingQueue<EventType> sys_event_queue;
EventBus& Event_bus = EventBus::get();

void sys_data_updata_timer(void)
{
    time_t now = time(NULL);
    shared_data.time_setcurrent(now);
    DrinkManager::instance().tick(now);
    SedentaryManager::instance().tick(now);
}

int main(int argc, char **argv)
{
    /* ── 初始化麦克风增益 (最大: 数字127/127, 模拟31/31) ── */
    system("amixer -c 0 cset name='ACodec_LP Digital Gain Volume' 100 2>/dev/null");
    system("amixer -c 0 cset name='ACodec_LP PGA Gain Volume' 28 2>/dev/null");

    std::thread ui_thread(lvgl_app);
    ui_thread.detach();

    std::thread ai_thread(ai_app);
    ai_thread.detach();

    /* ── 启动 BLE 客户端 (后台自动连接 ESP32) ── */
    BleHealthClient::instance().start();


    auto last_timer = std::chrono::steady_clock::now();

    while (1)
    {
        auto msg = sys_event_queue.pop_for(std::chrono::milliseconds(100));

        if (msg.has_value())
        {
            switch (*msg)
            {
            case EventType::SYS_BOOT_UPDATE:
                Event_bus.publish(EventType::SYS_BOOT_UPDATE); break;
            case EventType::SYS_TIMER_DATA_UPDATE:
                Event_bus.publish(EventType::SYS_TIMER_DATA_UPDATE); break;
            }
        }

        auto now = std::chrono::steady_clock::now();
        if (now - last_timer >= std::chrono::seconds(1))
        {
            sys_data_updata_timer();
            last_timer = now;
        }
    }

    return 0;
}
