#ifndef _EVENT_BUS_H_
#define _EVENT_BUS_H_
#include <functional>
#include <unordered_map>
#include <vector>
#include <mutex>


enum class EventType {
    SYS_BOOT_UPDATE,     //开机更新
    SYS_TIMER_DATA_UPDATE,

    AI_POSE_UPDATED,       // 姿态数据更新了
    AI_OD_UPDATED,        // 目标检测数据更新了
    AI_STOP_OD_UPDATED,
    //UI相关
    UI_DRINKED,        // 检测到喝水了
    UI_DRINK_REMIND,      //提醒喝水
    UI_SEDENTARY_REMIND,  //久坐提醒
    UI_SEDENTARY_STAND,   //站立成功 (离开>30s)
};
class EventBus {
public:
    using Callback = std::function<void(EventType)>;//一个回调处理多个事件类型
    
    static EventBus& get() {
        static EventBus instance;
        return instance;
    }
    
    // 订阅事件
    void subscribe(EventType type, Callback cb) {
        std::lock_guard<std::mutex> lock(mtx_);
        listeners_[type].push_back(cb);
    }
    
    // 发布事件，通知所有订阅者
    void publish(EventType type) {
        std::lock_guard<std::mutex> lock(mtx_);
        for (auto& cb : listeners_[type]) {
            cb(type); // 调用回调函数
        }
    }
private:
    std::unordered_map<EventType, std::vector<Callback>> listeners_;
    std::mutex mtx_;
};


#endif