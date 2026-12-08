# Rrobs

Receive-only LoRa observer firmware (PlatformIO, Arduino-ESP32 2.x) that publishes raw frames to MQTT for Rradmon.

- Message contract: Rradmon `docs/spec-v0.md` §5 (sibling repo `..\Rradmon`). Rradmon is the source of truth; change the spec there first.
- Radio HAL and board support are copied from Rrptr (`C:\Users\vk2tr\Documents\AI\Claude\Rrptr`, commit 940fe8c; later board files from 61c141f). Keep the provenance line at the top of each copied file and update `NOTICE.md` when copying more or changing copied code.
- New ESP32 boards come from Rrptr's `variants/`: copy `board_config.h` with the provenance line, add an env to `platformio.ini` (OLED boards take `${oled.lib_deps}`), and list it in `NOTICE.md` and the README's board table.
- Build: `C:\Users\vk2tr\.platformio\penv\Scripts\pio.exe run -e heltec_v3_sx1262` (one `-e` per board; all six ESP32 boards take about 10 minutes together). Only the Heltec V3 is tested on hardware.
- Check against Rradmon: run `rradmon run $M -db x.db` there (broker flags in Rradmon's `secret/mqtt.env`) and watch the observer appear.

## Rules

- `include/secrets.h` (optional build defaults) holds Wi-Fi and broker credentials and is git-ignored. Never commit it, and never write credentials into tracked files, commit messages or logs.
- The observer never transmits.
- Repo is private (github.com/dkmr27/Rrobs); push only when the user says.
