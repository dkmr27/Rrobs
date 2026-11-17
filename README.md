# Rrobs

A receive-only LoRa observer for [Rradmon](https://github.com/dkmr27/Rradmon),
the Reticulum radio mesh monitor. Rrobs listens on one Reticulum LoRa channel
and publishes every frame it hears to an MQTT broker; Rradmon subscribes,
reassembles, parses, deduplicates across observers and stores.

It never transmits.

Status: 0.2.0. Board: Heltec WiFi LoRa 32 V3 (ESP32-S3, SX1262).

## What it publishes

Rradmon observer messages v1 (Rradmon `docs/spec-v0.md` §5), under
`rradmon/v1/<freq>-<bw>-<sf>-<cr>/<observer>/`:

| Topic | QoS | Content |
| --- | --- | --- |
| `rx` | 1 | One raw LoRa frame (base64, including the RNode header byte), RSSI, SNR, observer time, per-boot sequence number |
| `chan` | 0 | Once a minute (`set chan`, 1 to 10 minutes): channel utilisation over the last minute and hour, current RSSI, noise floor |
| `status` | 1, retained | Every 60 s and on connect: online, board, software, radio settings, uptime, frame and error counts, Wi-Fi RSSI, battery. The broker sends `"online": false` as the last will. |

Frames heard while the broker is unreachable are dropped but still numbered,
so Rradmon sees them as sequence gaps.

The channel figures are measured by sampling the radio's RSSI every 100 ms: a
sample is busy while a frame is being received or the RSSI is 12 dB above the
noise floor. They are comparable in spirit to an RNode's channel report, not
identical.

## Build and flash

Requires [PlatformIO](https://platformio.org/).

```
pio run -e heltec_v3_sx1262 -t upload --upload-port COMx
pio device monitor -p COMx
```

Then set it up on the serial console (below). Nothing needs to be compiled in.

Optionally, build defaults in so a freshly flashed board needs no setup: copy
`include/secrets.example.h` to `include/secrets.h` and fill in Wi-Fi and the
broker (`secrets.h` is git-ignored; never commit it), and change the channel
in `platformio.local.ini` (also git-ignored):

```ini
[local]
build_flags = -DRROBS_FREQ_HZ=915000000
```

Settings saved on the console take precedence over these defaults.

## Serial console

Open the USB serial port at 115200 baud and type `help`. The settings are
stored in flash and take effect at the next `reboot`:

```
set wifi.ssid MyNetwork
set wifi.pass my wifi password
set mqtt.uri mqtt://192.168.1.10:1883
set mqtt.user observer
set mqtt.pass broker password
set radio 925.875,250,9,5
set position -33.86,151.21
reboot
```

| Command | What |
| --- | --- |
| `show` | All saved settings. Passwords show only as set or not set. |
| `status` | What is running: observer id, channel, Wi-Fi and IP, MQTT, frame counts, utilisation and noise floor |
| `set id <id>`, `set id default` | Observer id; the default is `rrobs-` plus the last six hex digits of the MAC address |
| `set wifi.ssid`, `set wifi.pass` | Wi-Fi network (2.4 GHz only). Without a network name Rrobs stays off Wi-Fi. |
| `set mqtt.uri`, `set mqtt.user`, `set mqtt.pass`, `set mqtt.prefix` | Broker: `mqtt://`, `mqtts://`, `ws://` or `wss://`; prefix default `rradmon/v1` |
| `set radio <MHz>,<kHz>,<SF>,<CR>` | Channel, checked against the radio chip |
| `set sync <hex>`, `set preamble <n>`, `set rxboost on\|off` | Sync word (Reticulum 0x12), preamble (18), SX126x boosted receive gain |
| `set position <lat>,<lon>`, `set position off` | Observer position, published in its status |
| `set chan <seconds>` | Channel report interval, 60 to 600 (or `1m` to `10m`) |
| `set display <minutes>`, `set display on\|off` | How long the screen stays on after boot or a press of the PRG button (default 5 minutes); `on` keeps it on, `off` keeps it dark |
| `screen` | Prints what the display shows |
| `log on\|off` | The per-frame and per-minute log lines, until reboot |
| `reboot` | Restart with the saved settings |
| `reset` | Delete all saved settings (type it twice); the build defaults apply after a reboot |

A value is the rest of the line, so Wi-Fi names and passwords may contain
spaces; leave it empty to clear the setting. Passwords are echoed as `*`.

## Display

The Heltec V3's OLED shows:

```
rrobs-ec4088          observer id
192.168.1.42 -52      IP address and Wi-Fi RSSI
MQTT connected
925.875 MHz SX1262    channel
BW 250k SF9 CR4/5
NF -89 dBm util 3%    noise floor, channel utilisation
rx 152 err 0          frames received, receive errors
last 4s -95/7.2dB     age, RSSI and SNR of the last frame
```

It goes dark after the `display` timeout to spare the OLED; press the PRG
button to wake it.

## Layout

| Path | What |
| --- | --- |
| `src/main.cpp` | Setup and main loop |
| `src/settings/Settings.*` | Settings in flash (NVS) over build defaults |
| `src/console/Cli.*` | Serial console |
| `src/display/Display.*` | OLED status screen (adapted from Rrptr) |
| `src/obs/Publisher.*` | MQTT messages (ESP-IDF MQTT client: QoS 1, last will, reconnect, TLS and WebSockets by URI) |
| `src/obs/ChannelStats.*` | Noise floor and utilisation |
| `src/board/ObsBoard.cpp` | ESP32 board services |
| `src/radio/`, `src/board/Board.*`, `src/board/RadioPins.h`, `variants/` | Radio HAL and board support copied from Rrptr (see `NOTICE.md`) |

## Planned

- Wi-Fi setup page and mDNS
- Direct USB connection to `rradmon observe` (RNode protocol), and nRF52 boards
- More boards (the radio code already supports LR1121 and LR2021)

## Licence

MIT. Third-party code and its origin: `NOTICE.md`.
