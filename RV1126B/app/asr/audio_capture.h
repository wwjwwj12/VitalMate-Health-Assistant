#ifndef _AUDIO_CAPTURE_H_
#define _AUDIO_CAPTURE_H_

#include <vector>
#include <string>
#include <atomic>
#include <thread>
#include <mutex>

class AudioCapture {
public:
    AudioCapture() = default;
    ~AudioCapture() { stop(); }

    bool start(const char *device = "default", int rate = 16000, int channels = 1);
    void stop();
    bool isRunning() const { return running_; }

    // Read all available samples since last call, normalized to float [-1, 1]
    // Returns true if data was read
    bool readAvailable(std::vector<float> &out);

    // Capture exactly duration_ms milliseconds of audio
    static std::vector<float> captureBlocking(int duration_ms,
                                              const char *device = "default",
                                              int rate = 16000, int channels = 1);

private:
    void readLoop();

    std::atomic<bool> running_{false};
    std::thread read_thread_;
    std::mutex buf_mtx_;
    std::vector<float> buffer_;
    int sample_rate_ = 16000;
    int channels_ = 1;
    int fd_ = -1;
};

#endif
