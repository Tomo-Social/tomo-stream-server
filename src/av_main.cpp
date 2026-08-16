#include "stream/gst_capture_source.h"
#include "video/webrtc_pipeline.h"
#include "webrtc/signaling_client.h"

#include <gst/gst.h>
#include <nlohmann/json.hpp>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <cctype>
#include <vector>

using json = nlohmann::json;

namespace {

std::atomic<bool> should_exit{false};

void handle_signal(int) { should_exit.store(true); }

std::string env_or(const char *name, const char *fallback = "") {
    const auto *value = std::getenv(name);
    return value && *value ? value : fallback;
}

unsigned env_uint(const char *name, unsigned fallback) {
    const auto value = env_or(name);
    if (value.empty()) return fallback;
    return static_cast<unsigned>(std::stoul(value));
}

unsigned bitrate_kbps(const std::string &value) {
    if (value.empty()) return 1500;
    const auto suffix = static_cast<char>(std::toupper(static_cast<unsigned char>(value.back())));
    const auto number = std::stoul((suffix == 'M' || suffix == 'K') ? value.substr(0, value.size() - 1) : value);
    return suffix == 'M' ? static_cast<unsigned>(number * 1000) : static_cast<unsigned>(suffix == 'K' ? number : number / 1000);
}

std::string quote_property(const std::string &value) {
    std::string escaped;
    escaped.reserve(value.size() + 2);
    escaped.push_back('"');
    for (const auto character : value) {
        if (character == '\\' || character == '"') escaped.push_back('\\');
        escaped.push_back(character);
    }
    escaped.push_back('"');
    return escaped;
}

class InputForwarder {
public:
    explicit InputForwarder(std::string path) : path_(std::move(path)) {
        if (path_.empty()) return;
        if (path_.size() >= sizeof(sockaddr_un::sun_path)) throw std::runtime_error("INPUT_SOCKET_PATH is too long");
        socket_ = ::socket(AF_UNIX, SOCK_DGRAM, 0);
        if (socket_ < 0) throw std::runtime_error("cannot create input forwarding socket");
    }

    ~InputForwarder() { if (socket_ >= 0) ::close(socket_); }

    void send(unsigned player, const std::uint8_t *data, std::size_t size) {
        if (socket_ < 0 || !data || size == 0) return;
        // Envelope v1: [version, player, raw DataChannel payload...].
        std::vector<std::uint8_t> packet;
        packet.reserve(std::min<std::size_t>(size, 65505) + 2);
        packet.push_back(1);
        packet.push_back(static_cast<std::uint8_t>(std::min(player, 255u)));
        packet.insert(packet.end(), data, data + std::min<std::size_t>(size, 65505));
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::copy(path_.begin(), path_.end(), address.sun_path);
        ::sendto(socket_, packet.data(), packet.size(), MSG_DONTWAIT,
                 reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    }

private:
    int socket_ = -1;
    std::string path_;
};

struct Runtime {
    std::unique_ptr<SignalingClient> signaling;
    std::unique_ptr<WebRtcPipeline> webrtc;
    std::mutex actions_mutex;
    std::vector<std::function<void()>> actions;
    std::uint64_t frames = 0;
} runtime;

void queue_action(std::function<void()> action) {
    std::lock_guard<std::mutex> lock(runtime.actions_mutex);
    runtime.actions.push_back(std::move(action));
}

void drain_actions() {
    std::vector<std::function<void()>> actions;
    {
        std::lock_guard<std::mutex> lock(runtime.actions_mutex);
        actions.swap(runtime.actions);
    }
    for (auto &action : actions) action();
}

std::string video_source_for(const std::string &kind) {
    const auto custom = env_or("VIDEO_SOURCE_PIPELINE");
    if (!custom.empty()) return custom;
    if (kind == "camera") return "v4l2src device=" + quote_property(env_or("VIDEO_DEVICE", "/dev/video0")) + " do-timestamp=true";
    if (kind == "desktop") return "ximagesrc display-name=" + quote_property(env_or("DISPLAY", ":0")) + " use-damage=false show-pointer=true";
    if (kind == "test") return "videotestsrc is-live=true pattern=smpte";
    throw std::runtime_error("STREAM_SOURCE must be camera, desktop, test, or provide VIDEO_SOURCE_PIPELINE");
}

std::string audio_source_for() {
    const auto custom = env_or("AUDIO_SOURCE_PIPELINE");
    if (!custom.empty()) return custom;
    if (env_or("CAPTURE_AUDIO", "1") == "0") return "audiotestsrc is-live=true wave=silence";
    const auto device = env_or("AUDIO_DEVICE");
    return device.empty() ? "pulsesrc do-timestamp=true" : "pulsesrc device=" + quote_property(device) + " do-timestamp=true";
}

} // namespace

int main() {
    try {
        std::signal(SIGTERM, handle_signal);
        std::signal(SIGINT, handle_signal);
        gst_init(nullptr, nullptr);

        const auto source_kind = env_or("STREAM_SOURCE", "test");
        const auto room = env_or("SIGNALING_ROOM");
        if (room.empty()) throw std::runtime_error("SIGNALING_ROOM is required");
        const auto signaling_url = env_or("SIGNALING_URL", "ws://signaling:8080/signaling");
        const auto access_token = env_or("SESSION_ACCESS_TOKEN");
        const auto width = env_uint("VIDEO_WIDTH", 1280);
        const auto height = env_uint("VIDEO_HEIGHT", 720);
        const auto fps = env_uint("VIDEO_FPS", 30);
        const auto sample_rate = env_uint("AUDIO_SAMPLE_RATE", 48000);
        const auto bitrate = bitrate_kbps(env_or("VIDEO_BITRATE", "2000K"));
        const auto run_for_seconds = env_uint("RUN_FOR_SECONDS", 0);
        const auto stop_at = std::chrono::steady_clock::now() + std::chrono::seconds(run_for_seconds);
        auto input = std::make_shared<InputForwarder>(env_or("INPUT_SOCKET_PATH"));

        runtime.signaling = std::make_unique<SignalingClient>();
        runtime.signaling->connect(signaling_url, room, access_token,
            [room](const std::string &type, const std::string &payload, const std::string &from) {
                if (type == "join") {
                    const auto message = json::parse(payload, nullptr, false);
                    if (message.is_discarded() || message.value("role", std::string()) == "host") return;
                    const auto peer_id = message.value("peerId", std::string());
                    const auto player = message.value("playerNumber", 0u);
                    if (!peer_id.empty() && player > 0) queue_action([peer_id, player]() { runtime.webrtc->add_peer(peer_id, player); });
                } else if (type == "leave") {
                    const auto message = json::parse(payload, nullptr, false);
                    const auto peer_id = message.is_discarded() ? std::string() : message.value("peerId", std::string());
                    if (!peer_id.empty()) queue_action([peer_id]() { runtime.webrtc->remove_peer(peer_id); });
                } else if ((type == "answer" || type == "candidate") && !from.empty()) {
                    queue_action([from, type, payload]() { runtime.webrtc->handle_signaling(from, type, payload); });
                }
            });

        runtime.webrtc = std::make_unique<WebRtcPipeline>();
        runtime.webrtc->start(width, height, fps, bitrate, sample_rate, runtime.signaling.get(), room,
            [input](unsigned player, const std::uint8_t *data, std::size_t size) { input->send(player, data, size); });

        GstCaptureSource source;
        source.start(video_source_for(source_kind), audio_source_for(), width, height, fps, sample_rate,
            [](const std::uint8_t *data, std::size_t size) {
                drain_actions();
                runtime.webrtc->push_rgba(data, size, runtime.frames++);
            },
            [](const std::int16_t *data, std::size_t frames) { runtime.webrtc->push_pcm(data, frames); });

        std::cout << "[STREAM] source=" << source_kind << " room=" << room << " video="
                  << width << "x" << height << "@" << fps << " audio=" << sample_rate << std::endl;
        while (!should_exit.load()) {
            if (run_for_seconds > 0 && std::chrono::steady_clock::now() >= stop_at) break;
            drain_actions();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        source.stop();
        runtime.webrtc->stop();
        runtime.signaling->close();
        std::cout << "[STREAM] stopped cleanly" << std::endl;
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << "[STREAM] fatal: " << error.what() << std::endl;
        return EXIT_FAILURE;
    }
}
