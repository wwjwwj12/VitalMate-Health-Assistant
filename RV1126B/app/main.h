#ifndef _MAIN_H_
#define _MAIN_H_

#include "blocking_queue.h"
#include "event_bus.h"
#include "share_data.h" 
#include "task_scheduler.h"

extern TaskScheduler AI_Scheduler;
extern SharedData&  shared_data; 
extern BlockingQueue<EventType> ai_event_queue; 
extern BlockingQueue<EventType> ui_event_queue; 
extern BlockingQueue<EventType> sys_event_queue; 
extern EventBus& Event_bus;
#endif