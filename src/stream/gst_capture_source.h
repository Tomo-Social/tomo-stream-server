#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

struct _GstElement;
using GstElement = _GstElement;

class GstCaptureSource {
public:
    using VideoHandler = std::function<void(const std::uint8_t *, std::size_t)>;
    using AudioHandler = std::function<void(const std::int16_t *, std::size_t)>;

    GstCaptureSource() = default;
    ~GstCaptureSource();

    GstCaptureSource(const GstCaptureSource &) = delete;
    GstCaptureSource &operator=(const GstCaptureSource &) = delete;

    void start(const std::string &video_source, const std::string &audio_source,
               unsigned width, unsigned height, unsigned fps, unsigned sample_rate,
               VideoHandler video_handler, AudioHandler audio_handler);
    void stop();
    bool active() const;

private:
    static int on_video_sample(void *sink, void *user_data);
    static int on_audio_sample(void *sink, void *user_data);

    GstElement *pipeline_ = nullptr;
    GstElement *video_sink_ = nullptr;
    GstElement *audio_sink_ = nullptr;
    unsigned width_ = 0;
    unsigned height_ = 0;
    VideoHandler video_handler_;
    AudioHandler audio_handler_;
};
