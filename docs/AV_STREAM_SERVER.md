# Tomo AV Stream Server

`av-stream-server` captura una fuente GStreamer y la publica por el mismo WebRTC usado por Tomo Retro. No enlaza Libretro ni conoce experiencias, usuarios o salas persistentes.

## Fuentes

```bash
# Cámara V4L2
STREAM_SOURCE=camera VIDEO_DEVICE=/dev/video0

# Escritorio X11
STREAM_SOURCE=desktop DISPLAY=:0

# Diagnóstico sin hardware
STREAM_SOURCE=test CAPTURE_AUDIO=0
```

Se pueden reemplazar las fuentes con `VIDEO_SOURCE_PIPELINE` y `AUDIO_SOURCE_PIPELINE`. El runtime normaliza video a RGBA y audio a PCM S16LE estéreo antes del encoder WebRTC.

Variables comunes: `SIGNALING_URL`, `SIGNALING_ROOM`, `SESSION_ACCESS_TOKEN`, `VIDEO_WIDTH`, `VIDEO_HEIGHT`, `VIDEO_FPS`, `VIDEO_BITRATE`, `AUDIO_SAMPLE_RATE`, `CAPTURE_AUDIO` e `INPUT_SOCKET_PATH`.

## Input

WebRTC entrega el payload binario original. Cuando existe `INPUT_SOCKET_PATH`, el runtime lo reenvía como datagrama Unix:

```text
[0x01][playerNumber][payload...]
```

El consumidor del socket define el protocolo y la acción final. Esto permite conectar teclado/ratón, control MIDI, comandos de una aplicación o cualquier esquema específico sin acoplarlo al transporte.

## Imagen

```bash
docker build -f Dockerfile.av -t tomo-av-stream-server:local .
```

La cámara necesita un device V4L2; escritorio necesita el socket X11; audio usa PulseAudio. En macOS esos recursos no aparecen directamente dentro de Docker Desktop, por lo que deben provenir de un worker Linux o de un pipeline personalizado accesible desde la VM.
