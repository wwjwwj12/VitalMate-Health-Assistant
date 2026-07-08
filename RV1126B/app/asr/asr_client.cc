#include "asr_client.h"
#include "llm/llm_client.h"
#include "Debug.h"
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>
#include <vector>
#include <fstream>
#include <chrono>
#include <cstdlib>

#define WORKSPACE_ID   "ws-3p5jmrubutz24z4d"
#define API_HOST        WORKSPACE_ID ".cn-beijing.maas.aliyuncs.com"
#define SUBMIT_URL      "https://" API_HOST "/api/v1/services/audio/asr/transcription"
#define TASK_URL_BASE   "https://" API_HOST "/api/v1/tasks/"

#define OSS_PATH        "oss://fdsfgsdg/asr_upload.wav"
#define OSS_DIR         "oss://fdsfgsdg/"
#define LOCAL_TMP_WAV   "/tmp/asr_upload.wav"

/* ============================================================================
 * 工具函数
 * ============================================================================ */
static std::string exec_cmd(const char* cmd) {
    std::string r; char b[512];
    FILE* p = popen(cmd, "r");
    if (!p) return "";
    while (fgets(b, sizeof(b), p)) r += b;
    pclose(p);
    return r;
}

static std::string curl_get(const std::string& url) {
    std::string key = LlmClient::instance().get_api_key();
    if (key.empty()) return "";
    std::ostringstream c;
    c << "curl -s --connect-timeout 10 -m 20 \"" << url << "\""
      << " -H \"Authorization: Bearer " << key << "\"";
    return exec_cmd(c.str().c_str());
}

static std::string curl_post(const std::string& url, const std::string& body,
                              const std::string& hdr = "") {
    std::string key = LlmClient::instance().get_api_key();
    if (key.empty()) return "";
    std::ostringstream c;
    c << "curl -s --connect-timeout 10 -m 20 -X POST \"" << url << "\""
      << " -H \"Authorization: Bearer " << key << "\""
      << " -H \"Content-Type: application/json\"";
    if (!hdr.empty()) c << " -H \"" << hdr << "\"";
    c << " -d '" << body << "'";
    D_ASR("curl: %s", c.str().c_str());
    return exec_cmd(c.str().c_str());
}

static std::string extract_str(const std::string& json, const char* key) {
    auto p = json.find(key);
    if (p == std::string::npos) return "";
    p += strlen(key);
    std::string o;
    while (p < json.size()) {
        if (json[p] == '\\' && p+1 < json.size()) {
            char n = json[p+1];
            if (n == 'n'||n=='\"'||n=='\\'||n=='/') { o += (n=='n')?'\n':n; p+=2; continue; }
        }
        if (json[p] == '\"') break;
        o += json[p]; p++;
    }
    return o;
}

/* ============================================================================
 * OSS 上传 + 预签名 URL
 * ============================================================================ */
static std::string upload_to_oss(const std::string& local_path) {
    std::ostringstream up;
    up << "ossutil --config-file /home/elf/.ossutilconfig cp -f "
       << local_path << " " << OSS_DIR << " 2>/dev/null";
    D_ASR("oss upload...");
    std::string up_out = exec_cmd(up.str().c_str());
    D_ASR("oss: %s", up_out.c_str());

    std::ostringstream sign;
    sign << "ossutil --config-file /home/elf/.ossutilconfig presign "
         << OSS_PATH << " --expires-duration 1h 2>/dev/null";
    std::string raw = exec_cmd(sign.str().c_str());

    size_t nl = raw.find('\n');
    std::string url = (nl != std::string::npos) ? raw.substr(0, nl) : raw;
    while (!url.empty() && url.back() == '\r') url.pop_back();

    D_ASR("presign: %s", url.c_str());
    printf("[ASR] OSS upload ok\n");
    return url;
}

/* ============================================================================
 * 异步转录: ① submit ② poll ③ download
 * ============================================================================ */
static std::string transcribe(const std::string& file_url, const std::string& model) {
    std::string escaped;
    for (char c : file_url) { if (c=='\\') escaped+="\\\\"; else if (c=='\"') escaped+="\\\""; else escaped+=c; }

    std::ostringstream body;
    body << "{\"model\":\"" << model << "\","
         << "\"input\":{\"file_urls\":[\"" << escaped << "\"]},"
         << "\"parameters\":{\"channel_id\":[0],"
         << "\"language_hints\":[\"zh\",\"en\"]}}";

    D_ASR("body: %s", body.str().c_str());

    std::string r1 = curl_post(SUBMIT_URL, body.str(), "X-DashScope-Async: enable");
    D_ASR("submit resp: %s", r1.c_str());

    std::string task_id = extract_str(r1, "\"task_id\":\"");
    if (task_id.empty()) {
        fprintf(stderr, "[ASR] submit failed: %s\n", r1.c_str());
        return "";
    }
    printf("[ASR] task: %s\n", task_id.c_str());

    // ② 轮询
    std::string task_url = TASK_URL_BASE + task_id;
    for (int i = 0; i < 30; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        std::string r2 = curl_get(task_url);
        if (r2.find("SUCCEEDED") != std::string::npos) {
            std::string turl = extract_str(r2, "\"transcription_url\":\"");
            if (turl.empty()) return extract_str(r2, "\"text\":\"");
            D_ASR("download result...");
            std::string r3 = curl_get(turl);
            std::string text = extract_str(r3, "\"text\":\"");
            printf("[ASR] ✓ %s\n", text.c_str());
            return text;
        }
        if (r2.find("FAILED") != std::string::npos) {
            fprintf(stderr, "[ASR] task failed\n");
            return "";
        }
        D_ASR("polling... %ds", i+1);
    }
    fprintf(stderr, "[ASR] timeout\n");
    return "";
}

/* ============================================================================
 * 单例
 * ============================================================================ */
AsrClient& AsrClient::instance() { static AsrClient i; return i; }

/* ============================================================================
 * PCM → WAV
 * ============================================================================ */
static void save_wav(const std::vector<float>& pcm, int sr, const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return;
    int bits=16, ch=1, ds=pcm.size()*2, fs=36+ds;
    auto w32=[&](int v){f.write((char*)&v,4);};
    auto w16=[&](short v){f.write((char*)&v,2);};
    f.write("RIFF",4); w32(fs); f.write("WAVE",4);
    f.write("fmt ",4); w32(16); w16(1); w16(ch); w32(sr); w32(sr*ch*2); w16(ch*2); w16(bits);
    f.write("data",4); w32(ds);
    for(float s:pcm){short v=(short)(s*32767.0f);f.write((char*)&v,2);}
}

/* ============================================================================
 * 公开接口
 * ============================================================================ */
std::string AsrClient::recognize_file_sync(const std::string& path) {
    std::string url = upload_to_oss(path);
    return url.empty() ? "" : transcribe(url, model);
}

void AsrClient::recognize_file(const std::string& path,
                                std::function<void(bool, const std::string&)> cb) {
    std::thread([path, cb, this]() {
        std::string url = upload_to_oss(path);
        std::string r = url.empty() ? "" : transcribe(url, model);
        if (cb) cb(!r.empty(), r);
    }).detach();
}

void AsrClient::recognize_pcm(const std::vector<float>& pcm, int sr,
                               std::function<void(bool, const std::string&)> cb) {
    save_wav(pcm, sr, LOCAL_TMP_WAV);
    std::thread([cb, this]() {
        std::string url = upload_to_oss(LOCAL_TMP_WAV);
        std::string r = url.empty() ? "" : transcribe(url, model);
        if (cb) cb(!r.empty(), r);
    }).detach();
}
