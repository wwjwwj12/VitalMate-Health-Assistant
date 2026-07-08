#ifndef _ASR_CLIENT_H_
#define _ASR_CLIENT_H_

#include <string>
#include <functional>
#include <vector>

/* ============================================================================
 * AsrClient — 阿里云 DashScope 云端语音识别
 * API Key: 与 LLM 共用 (DASHSCOPE_API_KEY)
 *
 * 模型名称: AsrClient::instance().model = "paraformer-realtime-v2";
 * ============================================================================ */

class AsrClient {
public:
    static AsrClient& instance();

    /* 异步识别 WAV 文件 (16kHz mono) */
    void recognize_file(const std::string& wav_path,
                        std::function<void(bool ok, const std::string& text)> callback);

    /* 异步识别 PCM 数据 */
    void recognize_pcm(const std::vector<float>& pcm, int sample_rate,
                       std::function<void(bool ok, const std::string& text)> callback);

    /* 同步版本 */
    std::string recognize_file_sync(const std::string& wav_path);

    /* 模型名称 (直接改) */
    std::string model = "fun-asr";
};

#endif
