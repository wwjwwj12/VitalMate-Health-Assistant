#ifndef _LLM_CLIENT_H_
#define _LLM_CLIENT_H_

#include <string>
#include <functional>

/* ============================================================================
 * llm_client — 通义千问 API 底层封装
 *
 * 依赖: libcurl (HTTP POST) + 环境变量 DASHSCOPE_API_KEY
 *
 * 用法:
 *   LlmClient::instance().chat("你好", [](bool ok, const std::string& reply) {
 *       if (ok) printf("回复: %s\n", reply.c_str());
 *   });
 * ============================================================================ */

class LlmClient {
public:
    static LlmClient& instance();

    /* 异步调用 (推荐): 在独立线程中执行 HTTP 请求, 完成后回调 */
    void chat_async(const std::string& system_prompt,
                    const std::string& user_message,
                    std::function<void(bool ok, const std::string& reply)> callback);

    /* 同步调用: 阻塞直到请求完成, 返回回复文本 */
    std::string chat_sync(const std::string& system_prompt,
                          const std::string& user_message);

    /* 设置超时 (秒) */
    void set_timeout(int sec) { timeout_sec_ = sec; }

    /* 设置模型 */
    void set_model(const std::string& model) { model_ = model; }

    /* 从环境变量/文件/默认值读取 API Key */
    std::string get_api_key() const;

private:
    LlmClient() = default;

    /* 解析 JSON 回复, 提取 choices[0].message.content */
    std::string parse_reply(const std::string& json) const;

    /* 构建请求体 JSON */
    std::string build_body(const std::string& system_prompt,
                           const std::string& user_message) const;

    std::string model_        = "qwen-plus";
    std::string api_url_      = "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions";
    int         timeout_sec_  = 15;
};

#endif
