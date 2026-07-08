#ifndef _WHISPER_MODEL_H_
#define _WHISPER_MODEL_H_

#include "whisper.h"
#include <string>
#include <vector>
#include <cstring>

class Whisper_Model {
public:
    Whisper_Model() { memset(&ctx_, 0, sizeof(ctx_)); }

    bool init(const char *encoder_path, const char *decoder_path,
              const char *vocab_path, const char *mel_filters_path);

    // audio_samples: 16kHz mono float PCM, is_chinese: true=中文 false=English
    std::string recognize(const std::vector<float>& audio_samples, bool is_chinese = true);

    ~Whisper_Model();

private:
    rknn_whisper_context_t ctx_;
    VocabEntry *vocab_ = nullptr;
    float *mel_filters_ = nullptr;
    bool initialized_ = false;
};

#endif
