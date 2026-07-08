#include "chat_bot.h"
#include "llm_client.h"
#include <cstdio>
#include <thread>

/* ============================================================================
 * 单例
 * ============================================================================ */
ChatBot& ChatBot::instance() {
    static ChatBot inst;
    return inst;
}

/* ===========================================================================
 * 同步对话
 * ============================================================================ */
std::string ChatBot::chat_sync(const std::string& user_msg) {
    printf("[ChatBot] 用户: %s\n", user_msg.c_str());
    std::string reply = LlmClient::instance().chat_sync(system_prompt_, user_msg);
    if (!reply.empty())
        printf("[ChatBot] AI: %s\n", reply.c_str());
    else
        fprintf(stderr, "[ChatBot] AI: (无回复)\n");
    return reply;
}

/* ============================================================================
 * 异步对话
 * ============================================================================ */
void ChatBot::chat(const std::string& user_msg,
                   std::function<void(bool ok, const std::string& reply)> callback) {
    printf("[ChatBot] 用户: %s\n", user_msg.c_str());
    LlmClient::instance().chat_async(system_prompt_, user_msg,
        [callback](bool ok, const std::string& reply) {
            if (ok && !reply.empty()) {
                printf("[ChatBot] AI: %s\n", reply.c_str());
            } else {
                fprintf(stderr, "[ChatBot] AI: (无回复)\n");
            }
            if (callback) callback(ok, reply);
        });
}
