#ifndef _VOICE_DETECTOR_H_
#define _VOICE_DETECTOR_H_

#include "audio_capture.h"
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <thread>
#include <deque>

class VoiceDetector {
public:
    using ResultCallback = std::function<void(const std::string&)>;

    VoiceDetector() = default;
    ~VoiceDetector() { stopListening(); }

    // Start VAD + capture, call callback with recognized text when speech ends
    bool startListening(ResultCallback cb,
                        float energy_thresh = 0.01f,
                        int timeout_sec = 5);

    void stopListening();
    bool isListening() const { return listening_; }

private:
    void vadLoop();
    float calcRMS(const std::vector<float>& chunk);

    AudioCapture capture_;
    std::atomic<bool> listening_{false};
    std::thread vad_thread_;
    ResultCallback callback_;

    // VAD parameters
    float energy_threshold_ = 0.01f;
    int speech_start_count_ = 8;   // ~160ms of speech to trigger
    int silence_end_count_ = 25;   // ~500ms of silence to end
    int timeout_sec_ = 5;

    // Speech buffer
    std::deque<float> pre_speech_;  // ~500ms buffer before trigger
    std::vector<float> speech_data_;
};

#endif
