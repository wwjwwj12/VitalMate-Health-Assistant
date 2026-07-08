#include "audio_capture.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <cerrno>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>

void AudioCapture::readLoop()
{
    const size_t chunk_samples = sample_rate_ / 50; // 20ms chunks
    const size_t chunk_bytes = chunk_samples * channels_ * sizeof(int16_t);
    std::vector<int16_t> raw(chunk_samples * channels_);

    while (running_)
    {
        if (fd_ < 0) break;

        ssize_t total = 0;
        while (total < (ssize_t)chunk_bytes && running_)
        {
            ssize_t n = read(fd_, (char*)raw.data() + total, chunk_bytes - total);
            if (n <= 0)
            {
                if (n == 0 || errno != EAGAIN) {  // EOF or real error → stop
                    running_ = false;
                    break;
                }
                // EAGAIN: 暂时无数据, 等 5ms 再试
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            total += n;
        }

        if (!running_) break;

        std::lock_guard<std::mutex> lock(buf_mtx_);
        for (size_t i = 0; i < chunk_samples; i++)
        {
            // Average multi-channel to mono if needed
            float val = 0;
            for (int ch = 0; ch < channels_; ch++)
                val += raw[i * channels_ + ch] / 32768.0f;
            val /= channels_;
            buffer_.push_back(val);
        }

        // Keep only last 30 seconds to bound memory
        size_t max_samples = sample_rate_ * 30;
        if (buffer_.size() > max_samples)
            buffer_.erase(buffer_.begin(), buffer_.begin() + buffer_.size() - max_samples);
    }
}

bool AudioCapture::start(const char *device, int rate, int channels)
{
    if (running_) return true;

    sample_rate_ = rate;
    channels_ = channels;

    // Build arecord command with unbuffered raw output piped to a fd
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "arecord -D %s -f S16_LE -r %d -c %d -t raw -q - 2>/dev/null",
             device, rate, channels);

    FILE *pipe = popen(cmd, "r");
    if (!pipe)
    {
        std::cerr << "AudioCapture: failed to start arecord" << std::endl;
        return false;
    }

    fd_ = fileno(pipe);
    // 不设 NONBLOCK, read 阻塞等待数据; stop() 通过 close pipe 唤醒

    running_ = true;
    read_thread_ = std::thread(&AudioCapture::readLoop, this);
    std::cout << "AudioCapture: started, device=" << device
              << " rate=" << rate << " ch=" << channels << std::endl;
    return true;
}

void AudioCapture::stop()
{
    running_ = false;
    if (fd_ >= 0)
    {
        close(fd_);  // 先关 pipe, 唤醒 read() 阻塞
        fd_ = -1;
    }
    if (read_thread_.joinable())
        read_thread_.join();
    std::cout << "AudioCapture: stopped" << std::endl;
}

bool AudioCapture::readAvailable(std::vector<float> &out)
{
    std::lock_guard<std::mutex> lock(buf_mtx_);
    if (buffer_.empty()) return false;
    out.swap(buffer_);
    return true;
}

std::vector<float> AudioCapture::captureBlocking(int duration_ms,
                                                  const char *device,
                                                  int rate, int channels)
{
    char cmd[256];
    // Calculate number of samples needed
    int samples = rate * duration_ms / 1000;
    int bytes = samples * channels * sizeof(int16_t);

    snprintf(cmd, sizeof(cmd),
             "arecord -D %s -f S16_LE -r %d -c %d -t raw -q -d %d 2>/dev/null",
             device, rate, channels, duration_ms);

    FILE *pipe = popen(cmd, "r");
    if (!pipe)
    {
        std::cerr << "AudioCapture: captureBlocking failed to start arecord" << std::endl;
        return {};
    }

    std::vector<int16_t> raw(samples * channels);
    size_t total = 0;
    while (total < raw.size() * sizeof(int16_t))
    {
        size_t n = fread((char*)raw.data() + total, 1,
                         raw.size() * sizeof(int16_t) - total, pipe);
        if (n <= 0) break;
        total += n;
    }
    pclose(pipe);

    std::vector<float> result(samples);
    for (int i = 0; i < samples; i++)
    {
        float val = 0;
        for (int ch = 0; ch < channels; ch++)
            val += raw[i * channels + ch] / 32768.0f;
        result[i] = val / channels;
    }
    return result;
}
