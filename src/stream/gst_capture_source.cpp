#include "gst_capture_source.h"

#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include <cstring>
#include <stdexcept>
#include <vector>

GstCaptureSource::~GstCaptureSource() { stop(); }

int GstCaptureSource::on_video_sample(void *opaque_sink, void *user_data) {
    auto *source = static_cast<GstCaptureSource *>(user_data);
    auto *sample = gst_app_sink_pull_sample(GST_APP_SINK(opaque_sink));
    if (!sample) return GST_FLOW_EOS;
    auto *caps = gst_sample_get_caps(sample);
    auto *buffer = gst_sample_get_buffer(sample);
    GstVideoInfo info{};
    GstVideoFrame frame{};
    if (caps && buffer && gst_video_info_from_caps(&info, caps) && gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ)) {
        const auto row_bytes = static_cast<std::size_t>(source->width_) * 4;
        std::vector<std::uint8_t> packed(row_bytes * source->height_);
        const auto *pixels = static_cast<const std::uint8_t *>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
        const auto stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
        for (unsigned row = 0; row < source->height_; ++row) {
            std::memcpy(packed.data() + static_cast<std::size_t>(row) * row_bytes,
                        pixels + static_cast<std::ptrdiff_t>(row) * stride, row_bytes);
        }
        if (source->video_handler_) source->video_handler_(packed.data(), packed.size());
        gst_video_frame_unmap(&frame);
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}

int GstCaptureSource::on_audio_sample(void *opaque_sink, void *user_data) {
    auto *source = static_cast<GstCaptureSource *>(user_data);
    auto *sample = gst_app_sink_pull_sample(GST_APP_SINK(opaque_sink));
    if (!sample) return GST_FLOW_EOS;
    auto *buffer = gst_sample_get_buffer(sample);
    GstMapInfo map{};
    if (buffer && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
        const auto frames = map.size / (sizeof(std::int16_t) * 2);
        if (frames > 0 && source->audio_handler_) {
            source->audio_handler_(reinterpret_cast<const std::int16_t *>(map.data), frames);
        }
        gst_buffer_unmap(buffer, &map);
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}

void GstCaptureSource::start(const std::string &video_source, const std::string &audio_source,
                             unsigned width, unsigned height, unsigned fps, unsigned sample_rate,
                             VideoHandler video_handler, AudioHandler audio_handler) {
    stop();
    width_ = width;
    height_ = height;
    video_handler_ = std::move(video_handler);
    audio_handler_ = std::move(audio_handler);
    const auto description = video_source
        + " ! queue leaky=downstream max-size-buffers=2 ! videoconvert ! videoscale ! videorate"
          " ! video/x-raw,format=RGBA,width=" + std::to_string(width) + ",height=" + std::to_string(height)
        + ",framerate=" + std::to_string(fps) + "/1 ! appsink name=video_sink emit-signals=true sync=false max-buffers=2 drop=true "
        + audio_source
        + " ! queue leaky=downstream max-size-buffers=8 ! audioconvert ! audioresample"
          " ! audio/x-raw,format=S16LE,layout=interleaved,channels=2,rate=" + std::to_string(sample_rate)
        + " ! appsink name=audio_sink emit-signals=true sync=false max-buffers=8 drop=true";
    GError *error = nullptr;
    pipeline_ = gst_parse_launch(description.c_str(), &error);
    if (!pipeline_) {
        const auto message = error ? error->message : "unknown GStreamer error";
        if (error) g_error_free(error);
        throw std::runtime_error("cannot create capture pipeline: " + std::string(message));
    }
    video_sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "video_sink");
    audio_sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "audio_sink");
    if (!video_sink_ || !audio_sink_) throw std::runtime_error("capture pipeline is missing appsinks");
    g_signal_connect(video_sink_, "new-sample", G_CALLBACK(&GstCaptureSource::on_video_sample), this);
    g_signal_connect(audio_sink_, "new-sample", G_CALLBACK(&GstCaptureSource::on_audio_sample), this);
    if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        throw std::runtime_error("capture source failed to enter PLAYING state");
    }
}

void GstCaptureSource::stop() {
    if (pipeline_) gst_element_set_state(pipeline_, GST_STATE_NULL);
    if (video_sink_) gst_object_unref(video_sink_);
    if (audio_sink_) gst_object_unref(audio_sink_);
    if (pipeline_) gst_object_unref(pipeline_);
    pipeline_ = nullptr;
    video_sink_ = nullptr;
    audio_sink_ = nullptr;
    video_handler_ = {};
    audio_handler_ = {};
}

bool GstCaptureSource::active() const {
    return pipeline_ != nullptr;
}
