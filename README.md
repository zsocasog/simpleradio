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

1. Match the pins and display profile to your wiring in [hardware.ini](hardware.ini). Copy [secrets.example.ini](secrets.example.ini) to a local `secrets.ini`.
2. In PlatformIO, upload the firmware with `pio run -t upload` and the web interface with `pio run -t uploadfs`. The first install needs both.
3. For initial Wi-Fi setup, join the radio’s **ESP32-WebRadio** network. Choose your language on the setup page, then connect the radio to your Wi-Fi. For later updates, use **System → Software update** in the web interface.

**Hardware.** Edit the values after the equals signs in `hardware.ini`. Choose the language, display and controls under `[radio]`. Set switches to `true` (enabled) or `false` (disabled). Match the GPIO numbers in each section to the labels on the module. PlatformIO checks the wiring and names both settings if two active devices use the same pin. Rebuild and upload the firmware for changes to take effect.

**Display.** For the MSP4031 use `display = ST7796`. In landscape, choose `rotation = 3` with the SD slot at the top or `rotation = 1` with the slot at the bottom. The panel profile sets color inversion automatically. Touch follows the display rotation.

**Touch.** For FT6236/FT6336U, set `touch = true`. The tested `[touch]` wiring is `sda = 13`, `scl = 21`, `rst = 4`. Set `rst = -1` if there is no separate CTP_RST wire. CTP_INT can remain disconnected. Leave `offset = 0` and check all four corners. The I²C address is `0x38`. On the radio's `/api/hardware` page, `touch.status` reads `ready` after detection. Encoders and IR work alongside touch. For a touch-only build, set `encoders = 0` and `remote = false`.

**Equalizer.** Tap the gear, then **EQ**. The 3-band and 10-band modes retain separate curves. Drag a bar or select its frequency and tap − or + for 1 dB steps. The radio saves on release. In 10-band mode, the top-right button opens factory presets and presets saved on the web. Flat resets all ten bands.

**Web shortcuts.** Under **System → Integrations**, open the settings for the available LED, rotary encoder and remote control.

**Player.** Tap the artwork or track details to reveal the icon bar. Double-tap to play or stop.

**One-finger swipe.** Start on the footer to change views or above it to change stations. Swipe left for next or right for previous. The bottom quarter of the screen still switches views when the footer is off or the controls are pinned. Tap a button to use it.

The icon bar provides previous station, play/stop, next station, the station list, volume and settings. Tap the artwork or leave the bar idle for 8.5 seconds to restore the selected footer.

The web **Controls** page shows **Touch**, **Rotary encoder** and **Remote control** tabs for the hardware available on your radio. The **Touch** tab sets the gap between taps from 160 to 500 ms. The default is 240 ms. A longer interval also delays the toolbar after a single tap.

**Appearance.** Tap the gear and open **Player footer**. Pick a category on the left, then a view on the right. **VU** offers three meter styles. **Player → Controls** pins the icon bar. **Off** hides the footer.

The gear also opens the theme colors, display inversion and the switch for a configured front LED. **Brightness** previews changes as you drag and saves when you let go. The minimum on the LCD is 5%. In **Scheduled** mode you can adjust daytime and nighttime levels separately. Set the switching times or sunrise and sunset schedule in the web interface.

**Volume on the player.** Swipe up or down on the artwork or track information, or tap the toolbar speaker. The percentage and three buttons replace the title and artist while the artwork stays visible. The VU or spectrum bars show the volume with a moving highlight. With the footer off, the cover or logo shrinks temporarily to make room.

**Two-finger gestures.** Place two fingers slightly apart on the player at about the same time. If the toolbar is visible, start above the buttons.

| Gesture | Result |
|---|---|
| Tap with two fingers | Mute or restore the previous volume |
| Drag both fingers up or down | Adjust brightness. Releasing saves the manual level or the currently active daytime or nighttime level. |
| Place two fingers side by side and swipe left or right | Switch to the next or previous footer view, including individual VU styles |

At `/api/hardware`, `touch.pairedFrames` counts reports with two contacts. Check `touch.lastPair` for the last recognized gesture or the reason it was rejected. If the second finger joins early in a horizontal swipe, moving both fingers together can switch the footer view. Adding a second finger during a volume drag cancels the drag.

Tap **− / +** for single steps, hold to repeat, or drag horizontally on the volume bar. Tap the center speaker to mute. Tap again to restore the level shown in dim text. The original view returns after 2 seconds when using the encoder, remote or web, 3 seconds after touch adjustments, or 5 seconds when opened from the toolbar. Tap the artwork to close it sooner. The first touch in standby wakes the screen.

**Stations** keeps the selection in the middle, with adjacent stations above and below. A small spectrum marks the station playing now. Swipe up for the next station or down for the previous one. Tap any row to play that station. Tap the back arrow or wait 20 seconds to return to the player.

The LCD guide shows one- and two-finger gestures on five pages in the footer. While the guide is open, tap the arrows or swipe across the guide to turn pages. Tap **×** to close it. Open **Controls → Touch** in the web interface to show it again.

Choose **⋯ → Change logo** or **Edit** on a saved station. Tap a thumbnail in the **Logo library** to select it. A check mark identifies the selected image. With more than eight images you can search by filename. The upload icon adds images to the library immediately. Choose **Save** to apply the selected logo to the station. You can also enter a path or URL.

**Sound → Equalizer.** Adjust ten bands from 31 Hz to 16 kHz by up to ±12 dB each. Drag to preview, release to save, or double-tap a band to reset it to 0 dB. The radio reserves headroom for boosts, so some presets may sound quieter. Bands at or above half the stream sample rate are skipped.

Choose one of eight factory presets or use **Save as** to store up to ten of your own on the radio. Use the pencil to replace or delete a preset. The original three-band EQ retains its settings separately. The existing MQTT `eq` command switches to that mode. **Audio output** contains channels and the volume curve. **Playback** contains startup and reconnect settings.

**Appearance.** Use **Player** for artwork, footer and colors, **Brightness** for display brightness and schedules, and **Standby** for idle behavior and the clock. The **Layout preview** animates the spectrum and all three VU styles to the same simulated beat, even when playback is stopped. In the **Station name** footer, names that don't fit scroll back and forth with a 1.4-second pause at each end.

The **LED** tab controls front light color, brightness and volume feedback. **LED type and wiring** opens automatically when no LED is configured. Save wiring changes separately and restart the radio to apply them.

For WS2812 lighting, enter separate LED counts for the **LED ring** and **Logo**. The logo can take its data signal from the ring’s DOUT or a separate GPIO. Set the logo count to 0 for a ring alone. By default the logo follows the ring color and brightness and stays steady during volume changes. The ring can show volume for three seconds after a change or continuously. The ring and logo each have a preview. Set their colors and brightness separately for normal use and standby, even with the display off.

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
| Previous volume view | Station manager |
| ![Previous LCD volume screen](.screenshots/lcd/volume.jpg) | ![Web station manager](.screenshots/live-stations.jpg) |

</details>

## License and support

[GNU GPL v3](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)

If you found SimpleRadio useful, you can buy me a coffee! <a href="https://ko-fi.com/zsoltsogorka" target="_blank" rel="noopener noreferrer"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a><br>
Thank you!
