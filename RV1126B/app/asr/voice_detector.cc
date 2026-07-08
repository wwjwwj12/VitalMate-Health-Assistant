#include "voice_detector.h"
#include "ai_manager.h"
#include "main.h"
#include <iostream>
#include <cmath>
#include <chrono>

float VoiceDetector::calcRMS(const std::vector<float>& chunk)
{
    if (chunk.empty()) return 0;
    float sum = 0;
    for (float v : chunk) sum += v * v;
    return std::sqrt(sum / chunk.size());
}

bool VoiceDetector::startListening(ResultCallback cb, float energy_thresh, int timeout_sec)
{
    if (listening_) return false;

    callback_ = cb;
    energy_threshold_ = energy_thresh;
    timeout_sec_ = timeout_sec;

    if (!capture_.start("default", 16000, 1))
        return false;

    // Clear buffers
    pre_speech_.clear();
    speech_data_.clear();

    listening_ = true;
    vad_thread_ = std::thread(&VoiceDetector::vadLoop, this);
    std::cout << "VoiceDetector: started listening" << std::endl;
    return true;
}

void VoiceDetector::stopListening()
{
    listening_ = false;
    if (vad_thread_.joinable()) vad_thread_.join();
    capture_.stop();
}

void VoiceDetector::vadLoop()
{
    enum { SILENCE, SPEECH } state = SILENCE;

    int silent_frames = 0;
    int speech_frames = 0;
    const size_t pre_speech_max = 16000 * 500 / 1000; // 500ms worth of samples
    auto start_time = std::chrono::steady_clock::now();

    while (listening_)
    {
        std::vector<float> chunk;
        if (!capture_.readAvailable(chunk) || chunk.empty())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        float rms = calcRMS(chunk);

        switch (state)
        {
        case SILENCE:
            // Keep pre-speech buffer
            pre_speech_.insert(pre_speech_.end(), chunk.begin(), chunk.end());
            while (pre_speech_.size() > pre_speech_max)
                pre_speech_.erase(pre_speech_.begin(),
                                  pre_speech_.begin() + pre_speech_.size() - pre_speech_max);

            if (rms > energy_threshold_)
            {
                speech_frames++;
                if (speech_frames >= speech_start_count_)
                {
                    state = SPEECH;
                    silent_frames = 0;
                    // Copy pre-speech buffer into speech data
                    speech_data_.assign(pre_speech_.begin(), pre_speech_.end());
                    std::cout << "VoiceDetector: speech start" << std::endl;
                }
            }
            else
            {
                speech_frames = 0;
            }
            break;

        case SPEECH:
            speech_data_.insert(speech_data_.end(), chunk.begin(), chunk.end());

            if (rms < energy_threshold_)
            {
                silent_frames++;
                if (silent_frames >= silence_end_count_)
                {
                    std::cout << "VoiceDetector: speech end, "
                              << speech_data_.size() / 16000.0f << "s captured" << std::endl;

                    // Trim silence at end
                    size_t trim = silence_end_count_ * chunk.size();
                    if (speech_data_.size() > trim)
                        speech_data_.resize(speech_data_.size() - trim);

                    // Pause pose model to free NPU for whisper
                    AI_Scheduler.task_stop("pose_model");

                    auto &model = AIModelManager::getInstance();
                    std::string result = model.Whisper_Run(speech_data_, true);

                    // Resume pose model
                    AI_Scheduler.task_start_now("pose_model");

                    if (callback_)
                        callback_(result);

                    // Stop after one recognition
                    listening_ = false;
                    return;
                }
            }
            else
            {
                silent_frames = 0;
            }
            break;
        }

        // Timeout
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - start_time).count();
        if (elapsed >= timeout_sec_)
        {
            std::cout << "VoiceDetector: timeout, no speech detected" << std::endl;
            if (callback_) callback_("");
            listening_ = false;
            return;
        }
    }
}
