#include "whisper_model.h"
#include "audio_utils.h"
#include <iostream>

bool Whisper_Model::init(const char *encoder_path, const char *decoder_path,
                         const char *vocab_path, const char *mel_filters_path)
{
    if (init_whisper_model(encoder_path, &ctx_.encoder_context) != 0) {
        std::cerr << "Whisper_Model: encoder init failed" << std::endl;
        return false;
    }
    if (init_whisper_model(decoder_path, &ctx_.decoder_context) != 0) {
        std::cerr << "Whisper_Model: decoder init failed" << std::endl;
        return false;
    }

    vocab_ = new VocabEntry[VOCAB_NUM];
    if (read_vocab(vocab_path, vocab_) != 0) {
        std::cerr << "Whisper_Model: vocab load failed" << std::endl;
        return false;
    }

    mel_filters_ = new float[N_MELS * MELS_FILTERS_SIZE];
    if (read_mel_filters(mel_filters_path, mel_filters_, N_MELS * MELS_FILTERS_SIZE) != 0) {
        std::cerr << "Whisper_Model: mel filters load failed" << std::endl;
        return false;
    }

    initialized_ = true;
    std::cout << "Whisper_Model initialized" << std::endl;
    return true;
}

std::string Whisper_Model::recognize(const std::vector<float>& audio_samples, bool is_chinese)
{
    if (!initialized_) { printf("[whisper] not initialized\n"); return ""; }

    printf("[whisper] recognize start: %zu samples\n", audio_samples.size());

    audio_buffer_t audio;
    audio.data = const_cast<float*>(audio_samples.data());
    audio.num_frames = audio_samples.size();
    audio.num_channels = 1;
    audio.sample_rate = SAMPLE_RATE;

    std::vector<float> x_mel;
    printf("[whisper] audio_preprocess...\n"); fflush(stdout);
    audio_preprocess(&audio, mel_filters_, x_mel);
    printf("[whisper] audio_preprocess done, x_mel=%zu\n", x_mel.size()); fflush(stdout);

    int task_code = is_chinese ? 50260 : 50259;
    std::vector<std::string> result;
    printf("[whisper] inference...\n"); fflush(stdout);
    inference_whisper_model(&ctx_, x_mel, mel_filters_, vocab_, task_code, result);
    printf("[whisper] inference done\n"); fflush(stdout);

    if (result.empty()) return "";

    std::string text;
    for (const auto &s : result) text += s;
    return text;
}

Whisper_Model::~Whisper_Model()
{
    if (vocab_) {
        for (int i = 0; i < VOCAB_NUM; i++) {
            free(vocab_[i].token);
        }
        delete[] vocab_;
    }
    delete[] mel_filters_;
    release_whisper_model(&ctx_.encoder_context);
    release_whisper_model(&ctx_.decoder_context);
}
