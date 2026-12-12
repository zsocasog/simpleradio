# SimpleRadio

[Magyar](README.hu.md)

SimpleRadio is an ESP32-S3 internet radio you can build yourself. Listen to your favorite stations and control playback from the radio or a browser on your local network.

![SimpleRadio playing a station on its LCD](.screenshots/lcd/player1.jpg)

## Features

- **LCD player** with station logos, album artwork and track information. Choose a VU meter, spectrum or clock view.
- **Web player and station manager** for phones and desktops, with station search, yoRadio-compatible CSV import/export, and audio and display settings.
- **Physical controls and integration** with rotary encoders, an optional IR remote and RGB lighting, plus MQTT discovery for Home Assistant.

![SimpleRadio web player](.screenshots/live-player.jpg)

## Hardware and setup

The reference build uses an **ESP32-S3 N16R8**, an **ILI9488 480×320 SPI LCD** and an **I²S DAC or amplifier** such as the MAX98357A. Display profiles are also available for the ST7796 (480×320) and ILI9341 (320×240).

1. Match the pins and display profile to your wiring in [hardware_config.h](src/config/hardware_config.h). Copy [secrets.example.ini](secrets.example.ini) to a local `secrets.ini`.
2. In PlatformIO, upload the firmware with `pio run -t upload` and the web interface with `pio run -t uploadfs`. The first install needs both.
3. For initial Wi-Fi setup, join the radio’s **ESP32-WebRadio** network. Choose your language on the setup page, then connect the radio to your Wi-Fi. For later updates, use **System → Software update** in the web interface.

**Display.** The display profile sets panel color inversion automatically. Select `DISPLAY_PROFILE_ST7796_480X320` for the MSP4031 (ST7796S + FT6336U). In landscape, set `DISPLAY_ROTATION` to `3` with the SD slot at the top or `1` with the slot at the bottom. Touch follows the display rotation, so leave `TOUCH_OFFSET_ROTATION` at `0`.

**Touch.** For FT6236/FT6336U touch, set `HAS_TOUCH` to 1 and match `TOUCH_SDA_PIN` and `TOUCH_SCL_PIN` to your wiring. The tested ESP32-S3 setup uses CTP_SDA → GPIO13, CTP_SCL → GPIO21 and CTP_RST → GPIO4. Set `TOUCH_RST_PIN` to `-1` if there is no separate reset wire. CTP_INT can remain disconnected.

The touch controller uses I²C address `0x38`. On the radio's `/api/hardware` page, `touch.status` reads `ready` after detection and `touch.contacts` increases with each new touch. Check the four corners and adjust `TOUCH_OFFSET_ROTATION` if needed. Encoders and IR work alongside touch. Set `ENCODER_COUNT` and `HAS_IR` to 0 for a touch-only build.

**Player.** Tap the artwork or track details to reveal the icon bar. Double-tap to play or stop. Swipe left for the next station or right for the previous one. These shortcuts also work when the controls are pinned.

The icon bar provides previous station, play/stop, next station, the station list, volume and settings. Tap the artwork or leave the bar idle for 8.5 seconds to restore the selected footer. In the web interface, **Controls → Touch** sets the gap between taps from 160 to 500 ms. The default is 240 ms. A longer interval also delays the toolbar after a single tap.

**Appearance.** Tap the gear and open **Player footer**. Pick a category on the left, then a view on the right. **VU** offers three meter styles. **Player → Controls** pins the icon bar. **Off** hides the footer.

The gear also opens the theme colors, display inversion and the switch for a configured front LED. **Brightness** previews changes as you drag and saves when you let go. The minimum on the LCD is 5%. In **Scheduled** mode you can adjust daytime and nighttime levels separately. Set the switching times or sunrise and sunset schedule in the web interface.

**Volume in one gesture.** Swipe up on the artwork or track information to raise the volume, or down to lower it. The VU or spectrum bars turn into a volume meter with the percentage at its right edge. Tap the percentage to open the detailed volume view. With the footer off, the usual artwork transition makes room for the meter and expands the cover or logo again afterwards. Other footer views and pinned controls also return after the adjustment.

The speaker icon also opens the detailed volume view. Use **− / +** for single steps, drag horizontally on the meter, or tap the small speaker to mute and restore. Tap the volume feedback shown by the encoder or IR to take over by touch. Swipe vertically to page through stations and tap a row to play it. The first touch in standby wakes the screen.

On first use the LCD shows both touch gestures. Open **Controls → Touch** in the web interface to show the guide again. Choose **⋯ → Change logo** on a saved station to select its logo. Open **⋯ → Logo library** at the top of the station list to upload multiple images.

LittleFS updates through the web interface preserve settings, stations and saved station logos.

During Wi-Fi setup you can give the radio a network name. For example, `kitchen-radio` opens at `http://kitchen-radio.local/` on a local network with mDNS support. Leave the field blank for a unique device name. You can change it later under **System → Overview → Network name**. The IP address still works.

![Display settings with LCD preview](.screenshots/live-display.jpg)

## Guides

- Choose the LCD and web interface language under **System → Overview → Language**. A single translation file adds a new choice on the next build. [Translation guide](docs/languages.md)
- [Home Assistant setup](docs/home-assistant.md) · [Front-panel RGB lighting (Hungarian)](docs/front-led.hu.md)

## Screenshots

Web screenshots from a running SimpleRadio with its Hungarian interface. The gallery also includes photos of the physical LCD.

<details>
<summary>More LCD photos and web screenshots</summary>

| LCD player with artwork | LCD station picker |
| --- | --- |
| ![LCD player with artwork](.screenshots/lcd/player2.jpg) | ![LCD station picker](.screenshots/lcd/station_picker.jpg) |
| Volume | Station manager |
| ![LCD volume screen](.screenshots/lcd/volume.jpg) | ![Web station manager](.screenshots/live-stations.jpg) |

</details>

## License and support

[GNU GPL v3](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)

If you found SimpleRadio useful, you can buy me a coffee! <a href="https://ko-fi.com/zsoltsogorka" target="_blank" rel="noopener noreferrer"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a><br>
Thank you!
