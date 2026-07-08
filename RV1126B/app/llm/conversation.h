#ifndef _CONVERSATION_H_
#define _CONVERSATION_H_

#include <string>
#include <functional>
#include <mutex>

/* ============================================================================
 * Conversation — 对话窗口 (摘要压缩模式)
 *
 * 不发送完整历史, 而是由大模型自动总结对话摘要, 后续请求只带摘要。
 * 节省 token, 避免历史过长。
 *
 * 用法:
 *   Conversation casual("你是一个友好的语音助手...");
 *   casual.ask("你好", [](bool ok, const std::string& reply) { ... });
 * ============================================================================ */

class Conversation {
public:
    Conversation(const std::string& system_prompt = "")
        : system_prompt_(system_prompt) {}

    void set_system_prompt(const std::string& prompt) { system_prompt_ = prompt; }

    /* 异步 */
    void ask(const std::string& user_msg,
             std::function<void(bool ok, const std::string& reply)> callback);

    /* 同步 */
    std::string ask_sync(const std::string& user_msg);

    /* 清空摘要和历史 */
    void clear() { std::lock_guard<std::mutex> lock(mtx_); summary_.clear(); }

    /* 是否有对话历史 */
    bool has_history() const { return !summary_.empty(); }

    /* 获取/设置摘要 (用于持久化) */
    std::string get_summary() const { std::lock_guard<std::mutex> lock(mtx_); return summary_; }
    void set_summary(const std::string& s) { std::lock_guard<std::mutex> lock(mtx_); summary_ = s; }

private:
    /* 构建发送给大模型的 messages JSON (system + 摘要 + user) */
    std::string build_body(const std::string& user_msg) const;

    /* 更新摘要 */
    void update_summary(const std::string& user_msg, const std::string& reply);

    std::string system_prompt_;
    std::string summary_;       // 压缩的对话历史
    mutable std::mutex mtx_;
};

#endif
