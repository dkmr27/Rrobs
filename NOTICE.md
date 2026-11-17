# Third-party code

## Rrptr

The radio and board-support code below was copied from
[Rrptr](https://github.com/dkmr27/Rrptr) at commit
`940fe8cabaa814c62114c74f3a8c824c3a377e7f`, under the MIT licence
(copy in `LICENSE.rrptr`). Each copied file starts with a line saying so.
Changes made here after copying are listed below the file.

| File | Notes |
| --- | --- |
| `src/radio/Radio.h`, `Radio.cpp`, `RadioBand.h` | Chip-independent radio HAL |
| `src/radio/sx126x/*` | SX1262 driver |
| `src/radio/lr11x0/*`, `src/radio/lr2021/*` | LR1121 and LR2021 drivers, for later boards |
| `src/board/Board.h`, `Board.cpp`, `RadioPins.h` | Board services and radio pin table |
| `variants/heltec_v3_sx1262/board_config.h` | Heltec V3 pins |
| `boards/partitions/esp32s3_8mb_ota.csv` | Partition table |
| `src/display/Display.*` | Adapted: Rrobs' own screen content, a display timeout setting and a `screen` console command |

The copied code keeps Rrptr's `RRPTR_*` macro names (for example
`RRPTR_MCU_ESP32`) so it can be compared with, and updated from, Rrptr
directly.

Rrptr's radio HAL is itself adapted from the radio HAL in openHop_modem
(https://github.com/dkmr27/openhop_modem, branch radio-hal, commit dad650f),
MIT licence, by the openHop_modem project and its contributors. Its
`receiving_packet()` is modelled on MeshCore's `CustomSX1262::isReceiving()`.

## Libraries

- [RadioLib](https://github.com/jgromes/RadioLib) (MIT)
- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306) and
  [Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library) (BSD), for the OLED
