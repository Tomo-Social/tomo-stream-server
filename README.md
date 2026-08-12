# Tomo Game Server

An ephemeral C++ cloud-gaming runtime. It loads a server-selected Libretro core, captures video/audio, streams them with GStreamer WebRTC, and applies controller input from the WebRTC DataChannel.

The signaling service creates one container per live room. This repository never exposes a browser-facing API and never stores user identity or account data.

## Contract

Input: `SIGNALING_URL`, `SIGNALING_ROOM`, `ROM_PATH`, `GAME`, video settings, and temporary TURN credentials.

Output: WebRTC media and controller DataChannel for each room participant.

Build and publish this image before deploying `tomo-signaling`; the image tag is supplied through `GAME_SERVER_IMAGE`.
