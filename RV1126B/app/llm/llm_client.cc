#include "llm_client.h"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <thread>
#include <sstream>
#include <array>

/* ============================================================================
 * 单例
 * ============================================================================ */
LlmClient& LlmClient::instance() {
    static LlmClient inst;
    return inst;
}

/* ============================================================================
 * API Key — 优先级: 环境变量 > 文件 > 默认硬编码
 * ============================================================================ */
#define DEFAULT_API_KEY "sk-ws-H.RXYILPY.Fq1G.MEYCIQDgcYgG6SM_KvvdIgybO7C-HVCMJGDWmvsquy55RY33rgIhAO6rtmRgaJ8RTw_EuoKh0OKu48LBtH5I7gYSkaZhtydn"

std::string LlmClient::get_api_key() const {
    // 1) 环境变量
    const char* env = std::getenv("DASHSCOPE_API_KEY");
    if (env && env[0]) return env;

    // 2) 文件 /userdata/dashscope_key
    FILE* f = fopen("/userdata/dashscope_key", "r");
    if (f) {
        char buf[256];
        if (fgets(buf, sizeof(buf), f)) {
            size_t len = strlen(buf);
            while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r'))
                buf[--len] = '\0';
            fclose(f);
            if (len > 0) return std::string(buf, len);
        }
        fclose(f);
    }

    // 3) 默认 Key
    return DEFAULT_API_KEY;
}

/* ============================================================================
 * 构建请求体 JSON (手动拼接, 避免 json 库依赖)
 * ============================================================================ */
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

std::string LlmClient::build_body(const std::string& system_prompt,
                                   const std::string& user_message) const {
    std::string body;
    body += "{\"model\":\"" + model_ + "\",\"messages\":[";
    body += "{\"role\":\"system\",\"content\":\"" + escape_json(system_prompt) + "\"},";
    body += "{\"role\":\"user\",\"content\":\"" + escape_json(user_message) + "\"}";
    body += "]}";
    return body;
}

/* ============================================================================
 * 解析回复 — 提取 choices[0].message.content
 * ============================================================================ */
std::string LlmClient::parse_reply(const std::string& json) const {
    const char* key = "\"content\":\"";
    auto pos = json.find(key);
    if (pos == std::string::npos) {
        fprintf(stderr, "[LLM] 解析失败: 未找到 content 字段\n");
        fprintf(stderr, "[LLM] 原始: %s\n", json.c_str());
        return "";
    }
    pos += strlen(key);

    std::string result;
    while (pos < json.size()) {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            char next = json[pos + 1];
            if (next == 'n')  { result += '\n'; pos += 2; continue; }
            if (next == '\"') { result += '\"'; pos += 2; continue; }
            if (next == '\\') { result += '\\'; pos += 2; continue; }
            if (next == 't')  { result += '\t'; pos += 2; continue; }
            if (next == 'r')  { result += '\r'; pos += 2; continue; }
        }
        if (json[pos] == '\"') break;
        result += json[pos];
        pos++;
    }
    return result;
}

/* ============================================================================
 * 执行 curl 命令并返回输出
 * ============================================================================ */
static std::string exec_curl(const std::string& cmd) {
    std::array<char, 256> buffer;
    std::string result;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        fprintf(stderr, "[LLM] popen 失败\n");
        return "";
    }
    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
        result += buffer.data();
    }
    int rc = pclose(pipe);
    if (rc != 0) {
        fprintf(stderr, "[LLM] curl 退出码: %d\n", rc);
    }
    return result;
}

/* ============================================================================
 * 同步调用
 * ============================================================================ */
std::string LlmClient::chat_sync(const std::string& system_prompt,
                                  const std::string& user_message) {
    std::string api_key = get_api_key();
    if (api_key.empty()) {
        fprintf(stderr, "[LLM] DASHSCOPE_API_KEY 未设置!\n");
        return "";
    }

    std::string body = build_body(system_prompt, user_message);

    // 组装 curl 命令 (避免临时文件, 用 -d 传 body)
    std::ostringstream cmd;
    cmd << "curl -s --connect-timeout " << timeout_sec_
        << " -X POST " << api_url_
        << " -H \"Authorization: Bearer " << api_key << "\""
        << " -H \"Content-Type: application/json\""
        << " -d '" << body << "'";

    printf("[LLM] 发送请求...\n");
    std::string response = exec_curl(cmd.str());

    if (response.empty()) {
        fprintf(stderr, "[LLM] 空回复\n");
        return "";
    }

    printf("[LLM] 回复 (%zu 字节)\n", response.size());
    return parse_reply(response);
}

/* ============================================================================
 * 异步调用
 * ============================================================================ */
void LlmClient::chat_async(const std::string& system_prompt,
                            const std::string& user_message,
                            std::function<void(bool, const std::string&)> callback) {
    std::thread([system_prompt, user_message, callback]() {
        std::string reply = LlmClient::instance().chat_sync(system_prompt, user_message);
        if (callback) callback(!reply.empty(), reply);
    }).detach();
}
