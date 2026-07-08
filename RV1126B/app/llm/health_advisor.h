#ifndef _HEALTH_ADVISOR_H_
#define _HEALTH_ADVISOR_H_

#include <string>
#include <functional>

/* ============================================================================
 * HealthAdvisor — 健康顾问
 * 读用户档案 + 当前生理指标 → 每次对话打包给大模型
 *
 * 用法:
 *   HealthAdvisor::instance().use_fever_profile = true;  // 切换模拟数据
 *   HealthAdvisor::instance().ask("我头疼", [](bool ok, const std::string& reply) {
 *       printf("%s\n", reply.c_str());
 *   });
 * ============================================================================ */

class HealthAdvisor {
public:
    static HealthAdvisor& instance();

    /* 模拟数据开关: true=体温偏高, false=正常 */
    bool use_fever_profile = false;

    /* 异步咨询 */
    void ask(const std::string& user_question,
             std::function<void(bool ok, const std::string& advice)> callback);

    /* 同步咨询 */
    std::string ask_sync(const std::string& user_question);

private:
    HealthAdvisor() = default;

    /* 读取用户健康档案 */
    std::string read_profile() const;

    /* 构建健康上下文 (档案 + 生理指标) */
    std::string build_context() const;

    /* 系统提示词 */
    static const char* system_prompt();
};

#endif
