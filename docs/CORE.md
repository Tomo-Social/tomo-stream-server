# Tomo Retro Core

Documentación técnica del runtime C++ que ejecuta una sesión de cloud gaming de **Tomo Retro**. Es la implementación Libretro del contrato genérico `stream-server`; no define el modelo completo de streaming de Tomo.

## 1. Responsabilidad

El core es un proceso efímero que atiende una sola room:

1. carga un core Libretro y una ROM seleccionados por signaling;
2. ejecuta el loop de emulación;
3. normaliza video y audio producidos por Libretro;
4. publica H.264 y Opus por WebRTC para cada participante;
5. recibe el estado de los controles por un DataChannel;
6. termina limpiamente cuando Docker envía `SIGTERM` o `SIGINT`.

El core **no** administra cuentas, permisos, catálogo, rooms persistentes ni archivos subidos. Tampoco expone una API HTTP al navegador. Esas responsabilidades pertenecen a `tomo-signaling`, `tomo-web` y al Experience SDK.

El spawner, manifest y contrato extensible para otras fuentes de video/audio/input están en [`../../STREAM_SERVER_SDK.md`](../../STREAM_SERVER_SDK.md).

## 2. Arquitectura

```mermaid
flowchart LR
  S[tomo-signaling] -->|crea contenedor + env + mounts| C[Tomo Retro Core]
  C -->|join como host| S
  W[tomo-web / navegador] <-->|offer, answer, ICE| S
  C -->|H.264 + Opus| W
  W -->|DataChannel input| C
  C --> L[Libretro core]
  L -->|framebuffer + PCM| C
  C -->|estado genérico| A[Experience SDK adapter]
```

### Componentes

| Componente | Archivo | Responsabilidad |
| --- | --- | --- |
| Runtime principal | `src/main.cpp` | Configuración, carga dinámica de Libretro, callbacks y loop de frames. |
| WebRTC | `src/video/webrtc_pipeline.*` | Codificación H.264/Opus, negociación por peer, ICE/TURN y DataChannel. |
| Señalización | `src/webrtc/signaling_client.*` | Cliente WebSocket, join como host, relay de SDP/ICE y reconexión. |
| Salida de diagnóstico | `src/video/gstreamer_pipeline.*` | Escritura opcional de video a archivo mediante GStreamer. |
| ABI Libretro | `src/emulator/libretro.h` | Tipos y constantes mínimas utilizadas por el runtime. |

## 3. Ciclo de vida

El entry point es `main()` en `src/main.cpp`.

1. Instala handlers para `SIGTERM` y `SIGINT`.
2. Lee configuración desde variables de entorno.
3. Inicializa GStreamer.
4. Abre el WebSocket de signaling en un hilo dedicado y entra a `SIGNALING_ROOM` con rol `host`.
5. Resuelve y abre el `.so` del core mediante `dlopen`.
6. Obtiene los símbolos obligatorios de Libretro mediante `dlsym`.
7. Registra callbacks de environment, video, audio e input.
8. Inicializa el core, lee la ROM completa y ejecuta `retro_load_game`.
9. Usa el FPS reportado por Libretro; `VIDEO_FPS` funciona como fallback.
10. Ejecuta `retro_run()` hasta recibir una señal o alcanzar `RUN_FOR_SECONDS`.
11. Descarga el juego, detiene pipelines, cierra signaling y libera la biblioteca.

Un fallo no recuperable escribe `[EMULATOR] fatal: ...` y termina con código distinto de cero. Docker usa `AutoRemove`, por lo que signaling debe observar logs antes de que el contenedor desaparezca.

## 4. Sistemas soportados

| `GAME` | Sistema | Core incluido | Ruta predeterminada | ROM predeterminada |
| --- | --- | --- | --- | --- |
| `nes` | NES | FCEUmm | `/opt/libretro/cores/fceumm_libretro.so` | `/roms/game.nes` |
| `snes` | SNES | Snes9x | `/opt/libretro/cores/snes9x_libretro.so` | `/roms/game.sfc` |
| `ps1` | PlayStation | PCSX-ReARMed | `/opt/libretro/cores/pcsx_rearmed_libretro.so` | `/roms/game.bin` |

`LIBRETRO_CORE` permite reemplazar la ruta para pruebas. Un valor de `GAME` desconocido detiene el proceso; no existe fallback silencioso.

PS1 necesita BIOS en el system directory. Signaling valida su existencia antes de crear el contenedor y monta el directorio de BIOS como `/system:ro`.

## 5. Video

### Normalización de framebuffer

Libretro puede entregar `XRGB8888`, `RGB565` o `0RGB1555`. `video_refresh` convierte todos los formatos a RGBA.

Algunos juegos, especialmente PS1, cambian de resolución durante el boot. Para evitar negociar WebRTC con una geometría transitoria, el core observa 30 frames y selecciona la resolución más frecuente como canvas estable. Los frames posteriores se recortan o rellenan dentro de ese canvas.

NES y SNES se escalan 2× con nearest-neighbor antes del encoder. PS1 y las rooms con `LOW_BANDWIDTH=1` conservan resolución nativa para reducir consumo de CPU y bitrate.

### Pipeline WebRTC

La cadena compartida produce:

- video H.264, payload RTP `96`, clock `90000`;
- audio Opus estéreo, payload RTP `97`, clock `48000`;
- `x264enc` con `tune=zerolatency`, preset `ultrafast`, dos threads y sin B-frames;
- keyframe aproximadamente cada dos segundos, además de los solicitados por WebRTC;
- colas leaky: un peer lento pierde frames antiguos en vez de acumular latencia.

Cada participante obtiene su propio `webrtcbin`, cola de video, cola de audio y DataChannel. El encoder y los tees son compartidos.

El bitrate de Opus es `24 kbps` cuando el bitrate de video es menor o igual a `800 kbps`; en los demás casos usa `40 kbps`.

### Salida de diagnóstico

Si `VIDEO_OUTPUT_PATH` tiene valor, se activa un pipeline adicional que escribe video a archivo. Prefiere H.264 y usa VP8/WebM como fallback. Esta salida sirve para diagnóstico y no sustituye WebRTC.

## 6. Audio

Libretro entrega PCM firmado de 16 bits. `audio_batch` contabiliza y envía frames al `audio_source` de GStreamer. La cadena convierte y remuestrea a 48 kHz antes de codificar Opus.

El sample rate de entrada proviene de `retro_system_av_info`; si no es válido, se usa 48 kHz.

## 7. Protocolo de controles

El DataChannel se llama `input` y se crea con:

- mensajes ordenados;
- `max-retransmits=0`;
- un estado completo por mensaje para que el siguiente paquete corrija cualquier pérdida.

Formato binario, little-endian:

| Byte | Contenido |
| --- | --- |
| `0` | Magic `0xFF`. |
| `1` | Bits `0..7` de botones presionados. |
| `2` | Bits `8..15` de botones presionados. |

El bit `N` corresponde a `RETRO_DEVICE_ID_JOYPAD_N`. Los puertos Libretro `0..3` representan jugadores `1..4`. Paquetes menores a tres bytes o con magic distinto se ignoran.

Botones reconocidos por la capa de producto: `B`, `A`, `X`, `Y`, `SELECT`, `START`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `L`, `R`, `L2` y `R2`.

## 8. Señalización

El core se conecta a `/signaling` usando `ws://` o `wss://` y envía:

```json
{ "type": "join", "room": "ROOM_ID", "role": "host" }
```

Eventos relevantes:

| Evento | Dirección | Uso |
| --- | --- | --- |
| `join` | signaling → core | Registra el peer propio o agrega un participante con su `playerNumber`. |
| `leave` | signaling → core | Elimina la rama WebRTC del peer. |
| `offer` | core → signaling → navegador | Oferta SDP por participante. |
| `answer` | navegador → signaling → core | Respuesta SDP. |
| `candidate` | ambos sentidos | Intercambio ICE dirigido al peer indicado. |

El cliente WebSocket corre en un hilo independiente para que `lws_service()` nunca detenga el loop de emulación. Si la conexión cae, reintenta automáticamente.

Cuando `PUBLIC_IP` está configurada, el core filtra candidatos ICE host de bridges Docker ajenos y candidatos TCP. Sin este filtro, una interfaz interna puede ganar prioridad aunque no transporte medios hacia internet.

TURN se configura por peer cuando existen las tres variables `TURN_URL`, `TURN_USERNAME` y `TURN_PASSWORD`; en caso contrario se usa STUN público.

## 9. Configuración

### Emulación y storage

| Variable | Default del binario | Uso |
| --- | --- | --- |
| `GAME` | `nes` | `nes`, `snes` o `ps1`. |
| `LIBRETRO_CORE` | Depende de `GAME` | Override del `.so` Libretro. |
| `ROM_PATH` | Depende de `GAME` | Ruta de la ROM dentro del contenedor. |
| `SYSTEM_DIRECTORY` | `/system` | BIOS y archivos de sistema. |
| `SAVE_DIRECTORY` | `/system/saves` | Directorio anunciado a Libretro para saves. |

En producción, ROMs y BIOS se montan read-only. El core anuncia `SAVE_DIRECTORY`, pero el montaje actual de `/system` también es read-only; por tanto, no debe asumirse persistencia de nuevos saves desde el contenedor.

### Medios y diagnóstico

| Variable | Default | Uso |
| --- | --- | --- |
| `VIDEO_FPS` | `60` | Fallback si el core no reporta FPS válido. |
| `VIDEO_BITRATE` | `1500K` en el binario; `2M` en la imagen | Acepta sufijo `K` o `M`. Signaling sobrescribe según el tier de room. |
| `LOW_BANDWIDTH` | `0` | Evita upscale y reduce costo de transporte. |
| `WEBRTC_DEBUG` | `0` | Reservada: el runtime la lee, pero todavía no cambia el comportamiento del pipeline. |
| `VIDEO_OUTPUT_PATH` | vacío | Archivo de video de diagnóstico. |
| `FRAME_DUMP_PATH` | vacío | Escribe un frame como PPM. |
| `FRAME_DUMP_FRAME` | `1` | Número de frame para el dump. |
| `RUN_FOR_SECONDS` | `0` | `0` ejecuta indefinidamente; otro valor habilita smoke tests. |

### Red

| Variable | Default | Uso |
| --- | --- | --- |
| `SIGNALING_URL` | `ws://signaling:8080/signaling` | Endpoint WebSocket. |
| `SIGNALING_ROOM` | ID aleatorio de seis caracteres | Room asignada por signaling. En producción siempre debe fijarse. |
| `SESSION_ACCESS_TOKEN` | vacío | Autentica el host y los jugadores de sesiones creadas mediante la API externa. |
| `PUBLIC_IP` | vacío | IP permitida al publicar candidatos ICE host. |
| `TURN_URL` | vacío | URL del servidor TURN/STUN. |
| `TURN_USERNAME` | vacío | Credencial TURN temporal. |
| `TURN_PASSWORD` | vacío | Credencial TURN temporal. |

Las credenciales TURN son secretas y de vida limitada. No deben persistirse ni escribirse en documentación, imágenes o logs de aplicación.

## 10. Contrato con signaling

`tomo-signaling` crea un contenedor por room y le entrega:

- `GAME`, `ROM_PATH`, `SIGNALING_URL`, `SIGNALING_ROOM` y `PUBLIC_IP`;
- bitrate y flag low-bandwidth;
- credenciales TURN nuevas;
- `/roms:ro` y, cuando existe, `/system:ro`;
- network mode `host`;
- `AutoRemove=true`;
- 1 CPU para NES/SNES o 3 CPU para PS1;
- 1 GiB de memoria sin swap adicional.

Las rooms permanentes pueden pausar, reanudar, reiniciar o reemplazar su contenedor. El watchdog de signaling renueva runtimes antes de que caduquen sus credenciales TURN y limpia contenedores huérfanos después de un redeploy.

## 11. Relación con el Experience SDK

El binario de este repositorio es el motor de Tomo Retro; no es por sí mismo el plugin de producto.

La integración se divide así:

- `tomo-signaling/src/experiences/tomo-retro.ts` implementa el adaptador runtime del Experience SDK;
- `tomo-web/src/experiences/tomo-retro/` contiene la view, estado y presentación del plugin;
- `tomo-signaling` traduce el estado del contenedor a `starting`, `running`, `paused`, `offline` o `error`;
- la metadata genérica publicada a Tomo incluye sistema, emulador y juego;
- `activateRoom` decide si Tomo Retro debe reiniciar el runtime al cambiar desde otra experiencia.

Esta separación permite registrar o retirar Tomo Retro sin introducir lógica de ROMs o Libretro en las views genéricas de rooms.

El contrato completo de integración está documentado en [`../../EXPERIENCE_SDK.md`](../../EXPERIENCE_SDK.md).

Para integrar el runtime desde otra plataforma, el cliente TypeScript y la API REST versionada se documentan en [`../../tomo-retro-sdk/README.md`](../../tomo-retro-sdk/README.md).

## 12. Build

La vía reproducible es Docker:

```bash
docker build -t tomo-game-server:local .
```

La imagen usa tres stages:

1. `core-builder`: descarga y compila FCEUmm, Snes9x y PCSX-ReARMed;
2. `build`: compila `game-server` con CMake y C++20;
3. `runtime`: instala GStreamer/libwebsockets y copia binario y cores.

Los repositorios Libretro se clonan con `--depth=1` sin fijar commit. Para builds de producción estrictamente reproducibles se recomienda fijar revisiones explícitas.

## 13. Smoke test

Usa una ROM propia y un directorio de salida temporal:

```bash
mkdir -p tmp/core-smoke
docker run --rm \
  -e GAME=nes \
  -e ROM_PATH=/roms/test.nes \
  -e RUN_FOR_SECONDS=5 \
  -e FRAME_DUMP_FRAME=60 \
  -e FRAME_DUMP_PATH=/output/frame.ppm \
  -v "$PWD/fixtures:/roms:ro" \
  -v "$PWD/tmp/core-smoke:/output" \
  tomo-game-server:local
```

El test es correcto si el proceso termina en cero y genera `tmp/core-smoke/frame.ppm`. La conexión a signaling puede reintentar durante una prueba aislada; no impide validar la carga de ROM y el framebuffer.

## 14. Agregar un sistema

Agregar un core no termina en el Dockerfile. Checklist mínimo:

1. Compilar el nuevo core en `core-builder` y copiar su `.so` a `/opt/libretro/cores`.
2. Agregar el nuevo `GAME` y sus defaults en `game_config()`.
3. Confirmar formatos de pixel, geometrías dinámicas, sample rate y soporte de ROM cargada en memoria.
4. Agregar extensiones, límites de upload, validación y detección en signaling.
5. Definir CPU/memoria y requisitos de BIOS en `prepareGameServerContainer`.
6. Añadir controles y botones compatibles en el plugin web de Tomo Retro.
7. Publicar sistema y nombre del core desde el adaptador del Experience SDK.
8. Probar creación, pausa, resume, restart, cambio de juego y cambio de experiencia.
9. Validar WebRTC en red directa y mediante TURN.

Si el nuevo core requiere opciones Libretro, hay que implementar `RETRO_ENVIRONMENT_GET_VARIABLE`; actualmente los cores usan sus defaults internos.

## 15. Observabilidad

Los prefijos de log forman el contrato operativo:

- `[EMULATOR]`: carga, core, FPS, shutdown y fallos fatales;
- `[VIDEO]`: geometría, frames, encoder y frame dumps;
- `[AUDIO]`: cantidad de muestras;
- `[WEBRTC]`: peers, SDP, ICE, pipeline y frames descartados;
- `[SIGNALING]`: conexión, cierre y reintentos.

Comandos útiles:

```bash
docker ps --filter ancestor=tomo-game-server
docker logs <container-id>
docker stats <container-id>
```

## 16. Diagnóstico rápido

| Síntoma | Revisar |
| --- | --- |
| `unsupported GAME` | Valor de `GAME` y soporte en `game_config()`. |
| `cannot open ROM_PATH` | Bind `/roms`, ruta entregada por signaling y permisos. |
| PS1 no inicia | BIOS presente, mount `/system` y compatibilidad del formato. |
| Room sin host | `SIGNALING_URL`, network mode host y logs `[SIGNALING]`. |
| WebRTC conectado sin imagen | Candidatos ICE, `PUBLIC_IP`, TURN y caps H.264. |
| Latencia crece | CPU quota, `dropped_frames`, bitrate, colas leaky y red del peer. |
| Imagen pequeña o cambia de tamaño | Votación inicial de canvas y modos de video del core. |
| Controles no responden | DataChannel `input`, magic `0xFF`, máscara little-endian y `playerNumber`. |
| El contenedor desaparece | `AutoRemove=true`; revisar logs de signaling y eventos Docker. |

## 17. Restricciones conocidas

- Máximo cuatro jugadores por runtime.
- Un proceso y un contenedor por room.
- Codificación por CPU; no hay passthrough de GPU.
- H.264/Opus son los codecs WebRTC de producción.
- No hay API de save states, rewind, cheats o core options.
- No hay persistencia garantizada de saves con los mounts read-only actuales.
- Los cambios de juego reemplazan el contenedor completo.
- El runtime no autentica peers: confía en signaling para asignar room, rol y número de jugador.
