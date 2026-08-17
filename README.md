<div align="center">

# Tomo Stream Server

### High-performance C++ runtimes for interactive camera, desktop and retro-gaming streams.

[![C++](https://img.shields.io/badge/C++-20-00599C?logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![GStreamer](https://img.shields.io/badge/media-GStreamer-E34F26?logo=gstreamer&logoColor=white)](https://gstreamer.freedesktop.org/)
[![WebRTC](https://img.shields.io/badge/transport-WebRTC-333333?logo=webrtc&logoColor=white)](https://webrtc.org/)
[![Docker](https://img.shields.io/badge/runtime-Docker-2496ED?logo=docker&logoColor=white)](https://www.docker.com/)
[![License](https://img.shields.io/badge/license-PolyForm_Noncommercial-orange)](LICENSE.md)

[Runtimes](#runtimes) · [Public docs](https://tomo-streaming-docs.pages.dev) · [Build](#build) · [Media contract](#media-contract) · [Input](#input-contract) · [Control Plane](https://github.com/Tomo-Social/tomo-streaming-control-plane)

</div>

Tomo Stream Server is the media-runtime layer of Tomo Streaming. A control plane launches one ephemeral container per session; the runtime captures a source, encodes H.264 and Opus, negotiates WebRTC with each participant, and receives low-latency input through a DataChannel.

This repository contains no accounts, profiles, friendships, messages, billing or social-network code.

## Runtimes

| Runtime | Executable | Dockerfile | Sources |
| --- | --- | --- | --- |
| **Tomo AV** | `av-stream-server` | `Dockerfile.av` | V4L2 camera, X11 desktop, test pattern and custom GStreamer pipelines |
| **Tomo Retro** | `game-server` | `Dockerfile` | NES, SNES and PS1 through isolated Libretro cores |

Both implementations inherit the same transport contract. Tomo Retro owns emulator-specific behavior; the WebRTC layer only transports opaque input bytes.

## Architecture

```mermaid
flowchart LR
  Source[Camera / Desktop / Libretro] --> Capture[Capture + Frame Pipeline]
  Capture --> Encoder[H.264 + Opus RTP]
  Encoder --> WebRTC[Per-peer webrtcbin]
  WebRTC <-->|offer / answer / ICE| Signaling[Tomo Control Plane]
  WebRTC <-->|Media + input DataChannel| Client[Browser / native client]
  WebRTC -->|Opaque input| Adapter[Application input adapter]
```

The process is intentionally ephemeral and stateless. The control plane owns session lifecycle, credentials and container limits.

## Build

### Camera and desktop runtime

```bash
docker build \
  -f Dockerfile.av \
  -t tomo-av-stream-server:local \
  .
```

Smoke-test without capture hardware:

```bash
docker run --rm \
  -e STREAM_SOURCE=test \
  -e CAPTURE_AUDIO=0 \
  -e SIGNALING_ROOM=smoke-test \
  -e SIGNALING_URL=ws://host.docker.internal:8090/signaling \
  -e VIDEO_WIDTH=640 \
  -e VIDEO_HEIGHT=360 \
  -e VIDEO_FPS=15 \
  -e RUN_FOR_SECONDS=3 \
  tomo-av-stream-server:local
```

### Tomo Retro runtime

```bash
docker build -t tomo-retro-stream-server:local .
```

The Retro image builds its Libretro cores in a dedicated stage and copies only the runtime artifacts into the final image.

### Native build

Ubuntu 24.04 packages are used by the Docker builds. The core requirements are CMake, a C++20 compiler, libwebsockets, nlohmann-json and GStreamer development packages for app, video, WebRTC and SDP.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

## Media contract

| Channel | Codec / format | RTP payload |
| --- | --- | --- |
| Video | H.264 | `96` |
| Audio | Opus | `97` |
| Input | Binary WebRTC DataChannel | `input` |

The AV runtime normalizes capture into RGBA video and interleaved S16LE stereo PCM before encoding. Slow consumers do not block capture: leaky queues and bounded appsinks discard stale frames.

## Common configuration

| Variable | Purpose |
| --- | --- |
| `SIGNALING_URL` | WebSocket endpoint of the control plane |
| `SIGNALING_ROOM` | Unique stream session identifier |
| `SESSION_ACCESS_TOKEN` | Host-only token injected by the control plane |
| `PUBLIC_IP` | Optional public ICE candidate address |
| `TURN_URL`, `TURN_USERNAME`, `TURN_PASSWORD` | Optional TURN relay |
| `VIDEO_WIDTH`, `VIDEO_HEIGHT`, `VIDEO_FPS` | Normalized output geometry |
| `VIDEO_BITRATE` | Encoder target such as `2000K` or `4M` |

### AV source configuration

| Variable | Purpose |
| --- | --- |
| `STREAM_SOURCE` | `camera`, `desktop` or `test` |
| `VIDEO_DEVICE` | V4L2 device; default `/dev/video0` |
| `DISPLAY` | X11 display; default `:0` |
| `CAPTURE_AUDIO` | `0` uses silence; otherwise PulseAudio |
| `AUDIO_DEVICE` | Optional PulseAudio source |
| `VIDEO_SOURCE_PIPELINE` | Custom GStreamer video source expression |
| `AUDIO_SOURCE_PIPELINE` | Custom GStreamer audio source expression |
| `INPUT_SOCKET_PATH` | Unix datagram target for application input |

### Tomo Retro configuration

| Variable | Purpose |
| --- | --- |
| `GAME` | `nes`, `snes` or `ps1` |
| `ROM_PATH` | Read-only ROM path inside the container |
| `SYSTEM_DIRECTORY` | BIOS/system directory |
| `SAVE_DIRECTORY` | Writable save directory |

## Performance and quality tuning

- `VIDEO_BITRATE` controls the shared H.264 target; start at `1500K` for retro sessions and increase for 720p/1080p AV sources.
- `LOW_BANDWIDTH=1` disables retro upscaling and avoids an extra framebuffer copy, reducing CPU and memory bandwidth on constrained workers.
- The WebRTC encoder uses two x264 threads, a bounded VBV and two-second keyframe intervals. This keeps latency predictable while avoiding keyframe bitrate spikes.
- Per-peer queues are leaky and bounded, so a slow viewer drops stale frames instead of increasing latency for the room.
- WebRTC input messages are capped at 64 KiB before reaching a source adapter.

Hardware encoders (VA-API/NVENC/VideoToolbox), per-peer congestion-aware bitrate, and a shared worker scheduler remain production roadmap items. They should be benchmarked against the target hardware before changing the default pipeline.

## Input contract

The shared WebRTC transport does not parse emulator controls or desktop events. It forwards the original binary DataChannel payload to the selected runtime.

For AV sessions with `INPUT_SOCKET_PATH`, the Unix datagram envelope is:

```text
byte 0      protocol version = 1
byte 1      player number
byte 2..N   original DataChannel payload
```

This keeps keyboard/mouse injection, MIDI, application commands and custom protocols outside the media engine. Use [`TomoStreamInput`](https://github.com/Tomo-Social/tomo-streaming-sdk#interactive-input) for the standard keyboard, pointer and wheel payloads.

Tomo Retro interprets its own compact full-controller-state packet inside `main.cpp`, preserving the plugin boundary.

## Documentation

- [AV Stream Server](docs/AV_STREAM_SERVER.md) — capture sources, environment and input forwarding.
- [Tomo Retro Core](docs/CORE.md) — Libretro lifecycle, systems and operations.
- [Control Plane](https://github.com/Tomo-Social/tomo-streaming-control-plane) — session API, spawner registry and signaling.
- [TypeScript SDK](https://github.com/Tomo-Social/tomo-streaming-sdk) — platform integration and input helpers.

## Operational model

- One container per active session.
- Separate host and player credentials.
- CPU and memory limits applied by the control plane.
- Read-only source mounts whenever possible.
- Clean `SIGTERM` shutdown for capture, WebRTC and signaling resources.
- No browser-facing REST API inside the media runtime.

## Status and license

The runtime is in **developer preview**. It is source-available under the [PolyForm Noncommercial License 1.0.0](LICENSE.md). Commercial hosting, embedding, resale or redistribution requires a [Tomo commercial license](COMMERCIAL-LICENSE.md).

---

<div align="center"><strong>Bring a source. Tomo turns it into an interactive experience.</strong></div>
