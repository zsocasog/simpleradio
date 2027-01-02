# Third-party notices

SimpleRadio uses the following direct PlatformIO dependencies. These
dependencies are downloaded during the build from the sources and versions
listed in `platformio.ini`; their original copyright and license terms remain
unchanged.

## Arduino-ESP32 USB Serial/JTAG

The ESP32-S3 build uses the Apache-2.0 licensed
[HWCDC.cpp from Arduino-ESP32 3.3.13](https://github.com/espressif/arduino-esp32/blob/3.3.13/cores/esp32/HWCDC.cpp).
`tools/hwcdc_poll.py` generates a project-local copy that samples the latched
host polling bit during monitor detection and clears it on a USB bus reset.
The installed framework is unchanged.

## ESP-mDNS

The local address reply adapter in `src/wifi/discovery_reply.cpp` uses a subset
of the packet and question layouts from the [ESP-mDNS 1.15.1 private header](https://github.com/espressif/esp-protocols/blob/mdns-v1.15.1/components/mdns/private_include/mdns_private.h).
Copyright 2015–2026 Espressif Systems (Shanghai) CO LTD.
Licensed under [Apache-2.0](https://www.apache.org/licenses/LICENSE-2.0).
The adapter selects immediate dispatch for the radio's own address records.
The installed component and other projects remain unchanged.

## ESP32-audioI2S

- Source: [schreibfaul1/ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S)
- Pinned revision: `6f44f0ab8d9a0889eaa4460b82d6b223b40dbddc`
- License: GNU General Public License v3.0

This is the main audio dependency and includes the decoder and audio
processing functionality used by the firmware. Its license is also the reason
SimpleRadio is distributed under GPLv3.

The build applies version-guarded patches in `tools/patch_audio_*.py` for HLS,
bounded network waits, I²S output monitoring and FLAC decoding. Local changes
also bound MPEG-TS polling and allow periodic idle time during long AAC decodes.
On the ESP32-S3 the FAAD build uses optimized floating-point code and hardware
rounding for clipped 16-bit PCM. The stereo output loop copies only valid
interleaved words. The decoder memory patch adapts three upstream fixes to
the pinned revision:

- [Bound FLAC output to the stereo buffer](https://github.com/schreibfaul1/ESP32-audioI2S/commit/bb6ca07a67b5e57775944c2e23ba0ae7d2de5317)
- [Release floating-point AAC FFT tables](https://github.com/schreibfaul1/ESP32-audioI2S/commit/63e44bd39b9b9bc665fd5ec0ae416057d2e645fd)
- [Compare FLAC workspace sizes in bytes](https://github.com/schreibfaul1/ESP32-audioI2S/commit/8d0b6932668696aa9233ed5fcc538229d2be6858)

## LovyanGFX

- Source: [lovyan03/LovyanGFX](https://github.com/lovyan03/LovyanGFX)
- Version: `1.3.2`
- License: FreeBSD license for the main library; bundled components and fonts
  retain their own notices.

## AsyncTCP

- Source: [ESP32Async/AsyncTCP](https://github.com/ESP32Async/AsyncTCP)
- Version: `3.6.1`
- License: GNU Lesser General Public License v3.0

## ESPAsyncWebServer

- Source: [ESP32Async/ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer)
- Version: `3.12.1`
- License: GNU Lesser General Public License v3.0

## ArduinoJson

- Source: [bblanchon/ArduinoJson](https://github.com/bblanchon/ArduinoJson)
- Version: `7.4.3`
- License: MIT

## PubSubClient

- Source: [knolleary/PubSubClient](https://github.com/knolleary/PubSubClient)
- Version: `2.8.0`
- License: MIT

## IRremoteESP8266

- Source: [crankyoldgit/IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266)
- Version: `2.9.0`
- License: GNU Lesser General Public License v2.1

## Attribution and source availability

### Noto Sans (LCD text and standby clock digits)

- Source: [The Noto Project Authors](https://github.com/notofonts/latin-greek-cyrillic)
- License: SIL Open Font License 1.1, Copyright 2022 The Noto Project Authors.
- Rasterized subsets are embedded in `src/display/lcd_font_data.h` and
  `src/display/lcd_clock_font_data.h`; the license is included in
  [licenses/NotoSans-OFL.txt](licenses/NotoSans-OFL.txt).

### Tabler Icons (web interface and touch display)

- Source: [tabler/tabler-icons](https://github.com/tabler/tabler-icons)
- Bundled revision: `ed177a085b652fe04ec4f37ced867c94621e7840`
- License: MIT, Copyright (c) 2020–2026 Paweł Kuna
- The web interface uses the outline symbols in `data/icons.svg`. The LCD
  uses rasterized versions in `src/display/touch_icon_data.h`. The full
  license is included in `data/licenses/tabler-icons.txt` and distributed
  with the web UI.

The project was inspired by [e2002/yoRadio](https://github.com/e2002/yoradio),
which is GPL-3.0 licensed. Any code copied from an upstream project must keep
the upstream copyright and license notices.

The `lib_deps` entries are intentionally pinned in `platformio.ini` so that a
build can reproduce the intended dependency set. The `.pio` directory is a
local build directory and is not part of this repository.
