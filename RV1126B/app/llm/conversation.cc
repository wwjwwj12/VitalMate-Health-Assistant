#include "conversation.h"
#include "llm_client.h"
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>

static std::string escape_json(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:   out += c;
        }
    }
    return out;
}

/* ============================================================================
 * 构建请求 body: system + 摘要 + user
 * ============================================================================ */
std::string Conversation::build_body(const std::string& user_msg) const {
    std::ostringstream ss;
    ss << "{\"model\":\"qwen-plus\",\"messages\":[";

    // 1) system prompt (含 Whisper 提示)
    ss << "{\"role\":\"system\",\"content\":\"" << escape_json(system_prompt_) << "\"}";

    // 2) 摘要 (如果存在)
    if (!summary_.empty()) {
        ss << ",{\"role\":\"system\",\"content\":\"[对话历史摘要] "
           << escape_json(summary_) << "\"}";
    }

    // 3) 当前用户消息
    ss << ",{\"role\":\"user\",\"content\":\"" << escape_json(user_msg) << "\"}";

    ss << "]}";
    return ss.str();
}

/* ============================================================================
 * 更新摘要: 只保留最近 600 字符
 * ============================================================================ */
void Conversation::update_summary(const std::string& user_msg, const std::string& reply) {
    std::lock_guard<std::mutex> lock(mtx_);
    summary_ += " 用户:" + user_msg + " 助手:" + reply;
    // 截断到最近 600 字
    if (summary_.size() > 600) {
        size_t cut = summary_.size() - 600;
        size_t space = summary_.find(' ', cut);
        if (space != std::string::npos && space < summary_.size() - 100)
            summary_ = summary_.substr(space + 1);
        else
            summary_ = summary_.substr(cut);
    }
}

/* ============================================================================
 * HTTP 请求 (popen curl)
 * ============================================================================ */
static std::string curl_post(const std::string& body) {
    std::string api_key = LlmClient::instance().get_api_key();
    if (api_key.empty()) return "";

    std::ostringstream cmd;
    cmd << "curl -s --connect-timeout 20"
        << " -X POST https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"
        << " -H \"Authorization: Bearer " << api_key << "\""
        << " -H \"Content-Type: application/json\""
        << " -d '" << body << "'";

    std::string resp;
    FILE* pipe = popen(cmd.str().c_str(), "r");
    if (!pipe) return "";
    char buf[512];
    while (fgets(buf, sizeof(buf), pipe)) resp += buf;
    pclose(pipe);

    const char* key = "\"content\":\"";
    auto pos = resp.find(key);
    if (pos == std::string::npos) return "";
    pos += strlen(key);
    std::string out;
    while (pos < resp.size()) {
        if (resp[pos] == '\\' && pos + 1 < resp.size()) {
            char n = resp[pos + 1];
            if (n == 'n')  { out += '\n'; pos += 2; continue; }
            if (n == '\"') { out += '\"'; pos += 2; continue; }
            if (n == '\\') { out += '\\'; pos += 2; continue; }
            if (n == 't')  { out += '\t'; pos += 2; continue; }
            if (n == 'r')  { out += '\r'; pos += 2; continue; }
        }
        if (resp[pos] == '\"') break;
        out += resp[pos]; pos++;
    }
    return out;
}

/* ============================================================================
 * 同步
 * ============================================================================ */
std::string Conversation::ask_sync(const std::string& user_msg) {
    std::string body = build_body(user_msg);
    printf("[对话] 请求 (%zu 字符)\n", body.size());
    std::string reply = curl_post(body);
    if (!reply.empty()) {
        update_summary(user_msg, reply);
        printf("[对话] 摘要: %s\n", summary_.c_str());
    }
    return reply;
}

/* ============================================================================
 * 异步
 * ============================================================================ */
void Conversation::ask(const std::string& user_msg,
                        std::function<void(bool ok, const std::string& reply)> callback) {
    std::string body = build_body(user_msg);
    std::string summary = summary_;  // 拷贝当前摘要
    printf("[对话] 请求 (%zu 字符)\n", body.size());

    std::thread([this, user_msg, body, callback, summary]() {
        std::string reply = curl_post(body);
        if (!reply.empty()) {
            update_summary(user_msg, reply);
        }
        if (callback) callback(!reply.empty(), reply);
    }).detach();
}
