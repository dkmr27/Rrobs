# Rrobs

A receive-only LoRa observer for [Rradmon](https://github.com/dkmr27/Rradmon),
the Reticulum radio mesh monitor. Rrobs listens on one Reticulum LoRa channel
and publishes every frame it hears to an MQTT broker; Rradmon subscribes,
reassembles, parses, deduplicates across observers and stores.

It never transmits.

Status: 0.2.0. Tested on the Heltec WiFi LoRa 32 V3; the other ESP32-S3
SX1262 boards below build and await testing on hardware.

## Boards

| Environment | Board | Screen | Button | Tested |
| --- | --- | --- | --- | --- |
| `heltec_v3_sx1262` | Heltec WiFi LoRa 32 V3 | OLED | PRG | yes |
| `heltec_v4_sx1262` | Heltec WiFi LoRa 32 V4 (V4.2 and V4.3, not the R8) | OLED | PRG | not yet |
| `heltec_v4r8_sx1262` | Heltec WiFi LoRa 32 V4 R8 | OLED | PRG | not yet |
| `lilygo_t3s3_sx1262` | LilyGO T3S3 V1.2, SX1262 version | OLED | BOOT | not yet |
| `xiao_s3_sx1262` | Seeed XIAO ESP32-S3 + Wio-SX1262 kit (B2B connector) | none | the kit's user button | not yet |
| `xiao_s3_sx1262_alt` | Seeed XIAO ESP32-S3 + SX1262 on the outer pins | none | D0 | not yet |

The pins of each come from Rrptr, where they are in use. Below, "the
button" means the one in this table. On the Heltec V4 the front-end module's
receive amplifier is always on.

On the Heltec V3 the serial console is the board's USB serial chip. On every
other board it is the ESP32-S3's own USB port.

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

Use the environment for your board from the table above. If an ESP32-S3
board with its own USB port does not take an upload, hold BOOT while
plugging it in, then upload again.

Then set it up from a phone (setup mode, below) or on the serial console.
Nothing needs to be compiled in.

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
| `set web.pass <password>` | Password for the settings web page on your network (user `admin`); empty: settings can be changed there only in setup mode |
| `set radio <MHz>,<kHz>,<SF>,<CR>` | Channel, checked against the radio chip |
| `set sync <hex>`, `set preamble <n>`, `set rxboost on\|off` | Sync word (Reticulum 0x12), preamble (18), SX126x boosted receive gain |
| `set position <lat>,<lon>`, `set position off` | Observer position, published in its status |
| `set chan <seconds>` | Channel report interval, 60 to 600 (or `1m` to `10m`) |
| `set display <minutes>`, `set display on\|off` | How long the screen stays on after boot or a press of the button (default 5 minutes); `on` keeps it on, `off` keeps it dark |
| `screen` | Prints what the display shows, also on boards without one |
| `setup` | Opens the setup Wi-Fi network, as holding the button for 5 s does |
| `log on\|off` | The per-frame and per-minute log lines, until reboot |
| `reboot` | Restart with the saved settings |
| `reset` | Delete all saved settings (type it twice); the build defaults apply after a reboot |

A value is the rest of the line, so Wi-Fi names and passwords may contain
spaces; leave it empty to clear the setting. Passwords are echoed as `*`.

## Setup mode and web page

With no Wi-Fi network set, Rrobs opens its own network, `Rrobs-setup-XXXX`,
with a random password shown on the display and the console (a board without
a screen shows it only on the console). Join it from a
phone; the settings page opens (or browse to `http://192.168.4.1`). Choose
your network, fill in the broker, save and reboot. Hold the button for 5
seconds (or type `setup`) to open setup mode again later; it closes after 30
minutes once Rrobs is on its network, and at the next reboot.

On your network, Rrobs answers at `http://<observer id>.local` (mDNS) and at
its IP address:

- `/`: status, open to anyone on the network
- `/settings`: the same settings as the console, with user `admin` and the
  `web.pass` password. Until a web password is set the settings page is off
  there, so set one in setup mode or on the console first.

Passwords are never shown or sent back; leave a password field empty to keep
it. A form with a mistake saves nothing. The page is plain HTTP, so use a web
password you use nowhere else.

## Direct USB: `rradmon observe -port`

Rrobs also works as a receive-only RNode on its USB serial port, so Rradmon
can use it like one, without Wi-Fi or a broker on the board:

```
rradmon observe -port COM29 -id my-observer -mqtt ... -freq 925875000 -bw 250000 -sf 9 -cr 5
rradmon run -port COM29 -db rradmon.db
```

It answers the part of the RNode protocol Rradmon uses (detect, version,
radio settings, promiscuous mode) and sends every frame with its RSSI and
SNR, and a channel report each second. Rradmon reports it as "RNode 0.2
ESP32": the version is Rrobs' own.

- The channel Rradmon asks for applies until it disconnects; it is not saved.
  Afterwards Rrobs goes back to its saved channel.
- While Rradmon is attached, Rrobs writes nothing else to the port and does not
  publish frames or channel reports over MQTT itself (its status still goes
  out), so nothing is counted twice. The display shows "USB host attached".
- Promiscuous mode is always on: Rrobs only sends raw frames, so Rradmon
  refuses `-promisc=false` with a clear message. It is not needed with Rrobs.
- Typing a console command also ends host mode.
- The Heltec V3's USB chip resets the board when the port is opened or
  closed. Rradmon allows for it; Rrobs is listening again a few seconds after.
  The other boards use the ESP32-S3's own USB port; whether opening it resets
  them is not tested yet.

## Display

On boards with an OLED it shows:

```
rrobs-ec4088.local    mDNS name (the observer id if too long)
192.168.1.42 -52      IP address and Wi-Fi RSSI
MQTT connected
925.875 MHz SX1262    channel
BW 250k SF9 CR4/5
NF -89 dBm util 3%    noise floor, channel utilisation
rx 152 err 0          frames received, receive errors
last 4s -95/7.2dB     age, RSSI and SNR of the last frame
```

It goes dark after the `display` timeout to spare the OLED; press the button
to wake it.

## Layout

| Path | What |
| --- | --- |
| `src/main.cpp` | Setup and main loop |
| `src/settings/Settings.*` | Settings in flash (NVS) over build defaults |
| `src/console/Cli.*` | Serial console |
| `src/display/Display.*` | OLED status screen (adapted from Rrptr) |
| `src/net/Web.*` | Web page, setup network, mDNS |
| `src/host/Host.*` | Direct USB host mode (RNode protocol subset) |
| `src/log/Log.*` | Log lines, silenced while a host is attached |
| `src/settings/Edit.cpp` | Setting checks shared by the console and the web page |
| `src/obs/Publisher.*` | MQTT messages (ESP-IDF MQTT client: QoS 1, last will, reconnect, TLS and WebSockets by URI) |
| `src/obs/ChannelStats.*` | Noise floor and utilisation |
| `src/board/ObsBoard.cpp` | ESP32 board services |
| `src/radio/`, `src/board/Board.*`, `src/board/RadioPins.h`, `variants/` | Radio HAL and board support copied from Rrptr (see `NOTICE.md`) |

## Planned

- nRF52 boards (USB host mode only, no Wi-Fi)
- Boards with other radios (the radio code already supports LR1121 and LR2021)

## Licence

MIT. Third-party code and its origin: `NOTICE.md`.
