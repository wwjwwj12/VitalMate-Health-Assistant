#include "health_advisor.h"
#include "conversation.h"
#include <cstdio>
#include <sstream>

/* ============================================================================
 * 单例
 * ============================================================================ */
HealthAdvisor& HealthAdvisor::instance() {
    static HealthAdvisor inst;
    return inst;
}

/* ============================================================================
 * 系统提示词
 * ============================================================================ */
const char* HealthAdvisor::system_prompt() {
    return
        "你是一位专业的 AI 健康顾问。每次对话都附带用户的健康档案和当前生理指标。"
        "核心规则:\n"
        "1. 用户数据可能不完整或有误, 无效字段(空值/未填写/0值)请忽略, 不要干扰判断\n"
        "2. 无关的信息自动忽略，不要在回复中体现\n"
        "3. 有关的信息需要在回复中体现\n"
        "3. 不要出现奇怪符号，就普通标点符号\n"
        "4. 若用户问的问题与健康顾问无关，一句话提醒用户即可\n"
        "5. 若用户问的问题与健康顾问有关，按照下面流程回复\n"
        "回复流程:\n"
        "1. 若用户描述症状,根据具体情况判断有哪些可能性，并对用户进行简单追问，以明确具体方向，不要加额外文字:\n"
        "一句话总结当前状况\n"
        "简要分析\n"
        "具体健康建议\n"
        "追问一两个关键问题"
        "2. 若用户描述其他有关健康的问题，简要回答即可:\n";
}

/* ============================================================================
 * 读取档案
 * ============================================================================ */
std::string HealthAdvisor::read_profile() const {
    FILE* f = fopen("/userdata/health_profile.txt", "r");
    if (!f) return "(未填写)\n";

    // 解析 key=value → 人类可读
    auto val = [](const std::string& k, const std::string& line) -> std::string {
        if (line.compare(0, k.size()+1, k+"=") != 0) return "";
        return line.substr(k.size()+1);
    };
    auto lookup = [&](const std::string& key, const std::string& all) -> std::string {
        std::istringstream ss(all);
        std::string line;
        while (std::getline(ss, line)) {
            std::string v = val(key, line);
            if (!v.empty()) return v;
        }
        return "";
    };

    std::string all, line; char buf[512];
    while (fgets(buf, sizeof(buf), f)) { all += buf; }
    fclose(f);

    std::ostringstream ctx;
    std::string v;
    v = lookup("age", all);    if (!v.empty() && v != "0") ctx << "年龄:" << v << "岁\n";
    v = lookup("gender", all); if (!v.empty()) ctx << "性别:" << (v=="0"?"男":"女") << "\n";
    v = lookup("height", all); if (!v.empty() && v != "0") ctx << "身高:" << v << "cm\n";
    v = lookup("weight", all); if (!v.empty() && v != "0") ctx << "体重:" << v << "kg\n";
    v = lookup("history", all); if (!v.empty()) ctx << "既往病史:" << v << "\n";
    v = lookup("meds", all);    if (!v.empty()) ctx << "用药情况:" << v << "\n";
    v = lookup("allergy", all); if (!v.empty()) ctx << "过敏史:" << v << "\n";
    v = lookup("smoke", all);   if (!v.empty()) ctx << "吸烟:" << (v=="1"?"是":"否") << "\n";
    v = lookup("drink", all);   if (!v.empty()) ctx << "饮酒:" << (v=="1"?"是":"否") << "\n";
    v = lookup("sleep", all);   if (!v.empty()) {
        int s = atoi(v.c_str());
        ctx << "睡眠质量:" << (s==0?"好":s==1?"一般":"差") << "\n";
    }
    return ctx.str();
}

/* ============================================================================
 * 构建上下文 (档案 + 当前生理指标)
 * ============================================================================ */
std::string HealthAdvisor::build_context() const {
    std::ostringstream ctx;
    ctx << "【用户健康档案】\n" << read_profile() << "\n";
    ctx << "【当前生理指标】\n";
    if (use_fever_profile) {
        ctx << "心率:78bpm 血氧:97% 体温:38.2°C (注意: 体温偏高)\n";
    } else {
        ctx << "心率:72bpm 血氧:98% 体温:36.5°C (正常)\n";
    }
    return ctx.str();
}

/* ============================================================================
 * 同步咨询
 * ============================================================================ */
std::string HealthAdvisor::ask_sync(const std::string& user_question) {
    static Conversation conv(system_prompt());

    std::string msg = build_context() + "\n【用户问题】\n" + user_question;
    printf("[健康顾问] 发送咨询...\n");
    std::string reply = conv.ask_sync(msg);
    printf("[健康顾问] 回复: %s\n", reply.c_str());
    return reply;
}

/* ============================================================================
 * 异步咨询
 * ============================================================================ */
void HealthAdvisor::ask(const std::string& user_question,
                         std::function<void(bool ok, const std::string& advice)> callback) {
    static Conversation conv(system_prompt());

    std::string msg = build_context() + "\n【用户问题】\n" + user_question;
    printf("[健康顾问] 发送咨询...\n");
    conv.ask(msg, [callback](bool ok, const std::string& reply) {
        printf("[健康顾问] 回复: %s\n", reply.c_str());
        if (callback) callback(ok, reply);
    });
}
