# SimpleRadio languages / Nyelvek

## English

Choose your language on the first Wi-Fi setup screen. The form switches immediately and keeps the network details you have entered. Once the radio connects, it saves your choice for the web interface and the radio display. You can change it later under **System → Overview → Language**. English and Magyar ship with the project.

### Add a translation

1. Copy [the translation template](../data/i18n/template.js) to the same directory using a language code as the filename, for example `data/i18n/de.js`.
2. Set `radio.code` to the filename without the extension (for example `"de"`) and `radio.name` to the language’s own name (`"Deutsch"`). This is the name shown in the selector.
3. Translate the display and firmware text in `radio.strings`, the twelve months from January and the seven weekdays from Sunday. Keep the `radio` object valid JSON. Translate the web interface in `dict`, preserving keys and placeholders such as `{count}`.
4. Run **PlatformIO → Build** in VS Code. It discovers the translation and produces both `firmware.bin` and `littlefs.bin`. Install the firmware first, then the matching web interface image through the radio’s update page. **Deutsch** will appear alongside the existing languages.

To change the default for a radio without a saved preference, set `UI_LANGUAGE` in [hardware_config.h](../src/config/hardware_config.h) to an installed language code. The template itself is excluded from the selector.

## Magyar

A nyelvet már az első Wi‑Fi-beállításkor kiválaszthatod. Az űrlap azonnal átvált, és megőrzi a beírt hálózati adatokat. Sikeres csatlakozáskor a rádió elmenti a választásodat a webfelülethez és a kijelzőhöz. Később a **Rendszer → Áttekintés → Nyelv** menüben válthatsz. A csomagban magyar és angol fordítás van.

### Új fordítás hozzáadása

1. Másold a [fordítási sablont](../data/i18n/template.js) ugyanabba a mappába, a nyelvkóddal elnevezve, például `data/i18n/de.js` néven.
2. A `radio.code` értéke egyezzen a kiterjesztés nélküli fájlnévvel (például `"de"`). A `radio.name` mezőbe a nyelv saját nevét írd (`"Deutsch"`). Ez jelenik meg a választóban.
3. Fordítsd le a kijelző és a firmware szövegeit a `radio.strings` részben, majd a hónapokat januártól és a hét napjait vasárnaptól kezdve. A `radio` objektum maradjon érvényes JSON. A webfelület szövegeit a `dict` részben fordítsd le. A kulcsokat és a `{count}` jellegű helyőrzőket őrizd meg.
4. A VS Code-ban indítsd el a **PlatformIO → Build** műveletet. Ez felismeri az új fordítást, és elkészíti a `firmware.bin` és a `littlefs.bin` fájlt is. A rádió frissítési oldalán először a firmware-t, majd a hozzá tartozó webfelületet telepítsd. Ezután a **Deutsch** is megjelenik a nyelvválasztóban.

A mentett beállítással még nem rendelkező rádió alapnyelvét a [hardware_config.h](../src/config/hardware_config.h) fájlban a `UI_LANGUAGE` értékével állíthatod be. A fordítási sablon kimarad a választható nyelvek közül.
