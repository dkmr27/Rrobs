# Rrobs

A receive-only LoRa observer for [Rradmon](https://github.com/dkmr27/Rradmon),
the Reticulum radio mesh monitor. Rrobs listens on one Reticulum LoRa channel
and publishes every frame it hears to an MQTT broker; Rradmon subscribes,
reassembles, parses, deduplicates across observers and stores.

It never transmits.

Status: 0.1.0, first build. Board: Heltec WiFi LoRa 32 V3 (ESP32-S3, SX1262).

## What it publishes

Rradmon observer messages v1 (Rradmon `docs/spec-v0.md` §5), under
`rradmon/v1/<freq>-<bw>-<sf>-<cr>/<observer>/`:

| Topic | QoS | Content |
| --- | --- | --- |
| `rx` | 1 | One raw LoRa frame (base64, including the RNode header byte), RSSI, SNR, observer time, per-boot sequence number |
| `chan` | 0 | Every 15 s: channel utilisation over the last minute and hour, current RSSI, noise floor |
| `status` | 1, retained | Every 60 s and on connect: online, board, software, radio settings, uptime, frame and error counts, Wi-Fi RSSI, battery. The broker sends `"online": false` as the last will. |

Frames heard while the broker is unreachable are dropped but still numbered,
so Rradmon sees them as sequence gaps.

The channel figures are measured by sampling the radio's RSSI every 100 ms: a
sample is busy while a frame is being received or the RSSI is 12 dB above the
noise floor. They are comparable in spirit to an RNode's channel report, not
identical.

## Build and flash

Requires [PlatformIO](https://platformio.org/).

1. Copy `include/secrets.example.h` to `include/secrets.h` and fill in Wi-Fi
   and the MQTT broker. `secrets.h` is git-ignored; never commit it.
2. The channel defaults to 925.875 MHz, 250 kHz, SF9, CR 4/5, sync 0x12. To
   change it without editing tracked files, create `platformio.local.ini`:

   ```ini
   [local]
   build_flags = -DRROBS_FREQ_HZ=915000000
   ```

3. Build and flash:

   ```
   pio run -e heltec_v3_sx1262 -t upload --upload-port COMx
   pio device monitor -p COMx
   ```

The observer id defaults to `rrobs-` plus the last six hex digits of the MAC
address; set `RROBS_OBSERVER_ID` in `secrets.h` to choose one.

## Layout

| Path | What |
| --- | --- |
| `src/main.cpp` | Setup and main loop |
| `src/obs/Publisher.*` | MQTT messages (ESP-IDF MQTT client: QoS 1, last will, reconnect, TLS and WebSockets by URI) |
| `src/obs/ChannelStats.*` | Noise floor and utilisation |
| `src/board/ObsBoard.cpp` | ESP32 board services |
| `src/radio/`, `src/board/Board.*`, `src/board/RadioPins.h`, `variants/` | Radio HAL and board support copied from Rrptr (see `NOTICE.md`) |

## Planned

- Settings over the serial console, stored in flash, instead of build-time secrets
- Status on the Heltec's OLED
- More boards (the radio code already supports LR1121 and LR2021)

## Licence

MIT. Third-party code and its origin: `NOTICE.md`.
