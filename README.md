# Tomo Stream Server

Este repositorio contiene el runtime genérico `av-stream-server` y la implementación especializada `game-server` de Tomo Retro. No contiene cuentas, perfiles, amistades, mensajes ni lógica de la red social Tomo.

An ephemeral C++ cloud-gaming runtime. It loads a server-selected Libretro core, captures video/audio, streams them with GStreamer WebRTC, and applies controller input from the WebRTC DataChannel.

This image is the Libretro-derived implementation of Tomo's generic `stream-server` contract. Other stream-server images may provide camera, desktop, rendered application, capture-card or other media sources without depending on Libretro.

The signaling service creates one container per live room. This repository never exposes a browser-facing API and never stores user identity or account data.

## Contract

Input: `SIGNALING_URL`, `SIGNALING_ROOM`, `ROM_PATH`, `GAME`, video settings, and temporary TURN credentials.

Output: WebRTC media and controller DataChannel for each room participant.

Build and publish this image before deploying `tomo-signaling`; the preferred image variable is `TOMO_RETRO_STREAM_SERVER_IMAGE`, with `GAME_SERVER_IMAGE` retained as a compatibility alias.

## Documentation

See [Tomo Retro Core](docs/CORE.md) for architecture, lifecycle, configuration, media/input protocols, SDK integration, operations and the checklist for adding another system.

See [Stream Server SDK](../STREAM_SERVER_SDK.md) for the generic spawner, manifest and media contracts.
