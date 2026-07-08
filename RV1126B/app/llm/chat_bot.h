#ifndef _CHAT_BOT_H_
#define _CHAT_BOT_H_

#include <string>
#include <functional>

/* ============================================================================
 * ChatBot — 日常对话 (Whisper → 大模型 → 串口输出)
 *
 * 用法:
 *   ChatBot::instance().chat("今天天气怎么样", [](bool ok, const std::string& reply) {
 *       if (ok) printf("AI: %s\n", reply.c_str());
 *   });
 * ============================================================================ */

class ChatBot {
public:
    static ChatBot& instance();

    /* 异步对话: 发送用户消息, 回调接收 AI 回复 */
    void chat(const std::string& user_msg,
              std::function<void(bool ok, const std::string& reply)> callback);

    /* 同步对话 */
    std::string chat_sync(const std::string& user_msg);

    /* 设置系统提示词 */
    void set_system_prompt(const std::string& prompt) { system_prompt_ = prompt; }

private:
    ChatBot() = default;
    std::string system_prompt_ =
        "你是一个友好的 AI 语音助手, 运行在嵌入式设备上。"
        "请用简洁、口语化的中文回复, 每句话控制在 50 字以内。"
        "保持对话自然流畅。";
};

#endif
