#ifndef _TASK_SCHEDULER_H_
#define _TASK_SCHEDULER_H_
#include <iostream>
#include <thread>
#include <deque>
#include <vector>
#include <condition_variable>
#include <functional>
struct Task
{
    std::string id;
    std::chrono::steady_clock::time_point next_run;
    std::chrono::milliseconds interval;
    std::function<void()> action;
};

class TaskScheduler
{
private:
    std::vector<Task> tasks;
    std::mutex mtx;
    std::condition_variable my_cv;


public:

    // 获取单例实例
 
    void add_task(std::string id, std::chrono::milliseconds interval, std::function<void()> action)
    {
        std::lock_guard<std::mutex> lock(mtx);
        tasks.push_back({id, std::chrono::steady_clock::now(), interval, action});
        my_cv.notify_one();
    }

    /* 一次性任务: delay_ms 毫秒后执行一次, 自动删除 */
    void add_once_task(std::string id, std::chrono::milliseconds delay, std::function<void()> action)
    {
        std::lock_guard<std::mutex> lock(mtx);
        auto wrapper = [this, id, action]() {
            action();
            this->task_delete(id);
        };
        tasks.push_back({id, std::chrono::steady_clock::now() + delay, std::chrono::milliseconds(0), wrapper});
        my_cv.notify_one();
    }
    void set_task_interval(std::string id, std::chrono::milliseconds interval)
    {
        std::lock_guard<std::mutex> lock(mtx);
        for (auto it = tasks.begin(); it != tasks.end();)
        {
            if (id == it->id)
            {
                it->interval = interval;
                it->next_run = std::chrono::steady_clock::now() + interval;
                my_cv.notify_one();
                return;
            }
            else
            {
                it++;
            }
        }
    }
    void task_start_now(std::string id)
    {
        std::lock_guard<std::mutex> lock(mtx);
        for (auto it = tasks.begin(); it != tasks.end();)
        {
            if (id == it->id)
            {
                it->next_run = std::chrono::steady_clock::now();
                my_cv.notify_one();
                return;
            }
            else
            {
                it++;
            }
        }
    }
    void task_delete(std::string id)
    {
        std::lock_guard<std::mutex> lock(mtx);
        for (auto it = tasks.begin(); it != tasks.end();)
        {
            if (id == it->id)
            {
                it = tasks.erase(it);
                my_cv.notify_one();
                return;
            }
            else
            {
                it++;
            }
        }
    }
    void task_stop(std::string id)
    {
        std::lock_guard<std::mutex> lock(mtx);
        for (auto it = tasks.begin(); it != tasks.end();)
        {
            if (id == it->id)
            {
                it->next_run = std::chrono::steady_clock::time_point::max();
                my_cv.notify_one();
                return;
            }
            else
            {
                it++;
            }
        }
    }
 void work_loop(void){
    while (1)
    {
        std::unique_lock<std::mutex> lock(mtx);
        // 找到下一个要执行的任务
        auto now = std::chrono::steady_clock::now();
        auto next_time = std::chrono::steady_clock::time_point::max();
        Task *next_task = nullptr;

        for (auto &task : tasks)
        {
            if (task.next_run < next_time)
            {
                next_time = task.next_run;
                next_task = &task;
            }
        }

        if (next_task)
        {
            // 计算需要等待的时间
            if (next_time > now)
            {
                auto status = my_cv.wait_until(lock, next_time);
                if (status == std::cv_status::no_timeout)
                {
                    continue;
                }
            }

            // 执行任务（不持有锁，避免阻塞其他任务）
            if (next_task->next_run <= std::chrono::steady_clock::now())
            {
                std::string task_id = next_task->id;  // 保存 ID, 防止自删后指针失效
                lock.unlock();
                next_task->action();
                lock.lock();
                // action 可能已删除自身, 重新查找
                Task* t = nullptr;
                for (auto& task : tasks) {
                    if (task.id == task_id) { t = &task; break; }
                }
                if (t) {
                    auto now2 = std::chrono::steady_clock::now();
                    if (t->next_run <= now2) {
                        t->next_run = now2 + t->interval;
                    }
                }
            }
        }
        else
        {
            my_cv.wait(lock);
        }
    }
    
    
 }
    
    std::vector<Task> &get_tasks()
    {
        return tasks;
    }
    std::condition_variable &get_cv()
    {
        return my_cv;
    }
    std::mutex &get_mutex()
    {
        return mtx;
    }
};
#endif