# SimpleRadio

[English](README.md)

A SimpleRadio egy otthon is megépíthető, ESP32-S3 alapú internetrádió. A lejátszást a készüléken vagy a helyi hálózaton, böngészőből is vezérelheted.

![A SimpleRadio LCD-je lejátszás közben](.screenshots/lcd/player1.jpg)

## Főbb funkciók

- **LCD-lejátszó** állomáslogóval, albumborítóval és műsorinformációval. A kijelzőn VU-mérő, spektrum vagy óra is megjeleníthető.
- **Webes lejátszó és állomáskezelő** mobilra és asztali gépre, állomáskereséssel, yoRadio-kompatibilis CSV-importtal és -exporttal, valamint hang- és kijelzőbeállításokkal.
- **Vezérlés és integráció** forgóenkóderrel, opcionális infrás távirányítóval és RGB-világítással, valamint automatikus MQTT-felismeréssel a Home Assistantban.

![A SimpleRadio webes lejátszója](.screenshots/live-player.jpg)

## Hardver és telepítés

A referencia-összeállítás egy **ESP32-S3 N16R8** modulra, egy **ILI9488 480×320-as SPI LCD-re** és egy **I²S DAC-ra vagy erősítőre** épül (például MAX98357A). ST7796 (480×320) és ILI9341 (320×240) kijelzőhöz is van profil.

1. A [hardware_config.h](src/config/hardware_config.h) fájlban állítsd be a bekötésednek megfelelő lábkiosztást és kijelzőprofilt. A [secrets.example.ini](secrets.example.ini) mintát másold át egy helyi `secrets.ini` fájlba.
2. PlatformIO-ban töltsd fel a firmware-t a `pio run -t upload`, a webfelületet pedig a `pio run -t uploadfs` paranccsal. Első telepítéskor mindkettő szükséges.
3. Az első beállításhoz csatlakozz a rádió **ESP32-WebRadio** hálózatához. A beállítóoldalon válassz nyelvet, majd csatlakoztasd a rádiót a saját Wi-Fi-hálózatodhoz. Később a webfelület **Rendszer → Szoftverfrissítés** oldalán frissíthetsz.

**Kijelző.** A profil automatikusan beállítja a panel színinverzióját. Az MSP4031 (ST7796S + FT6336U) modulhoz válaszd a `DISPLAY_PROFILE_ST7796_480X320` profilt. Fekvő helyzetben, ha az SD-nyílás felül van, a `DISPLAY_ROTATION` értéke `3`, ha alul, akkor `1`. Az érintés követi a kép forgatását, a `TOUCH_OFFSET_ROTATION` maradjon `0`.

**Érintés.** FT6236/FT6336U vezérlőhöz állítsd a `HAS_TOUCH` értékét 1-re, és add meg a bekötött `TOUCH_SDA_PIN` és `TOUCH_SCL_PIN` GPIO-kat. Az ESP32-S3-on kipróbált bekötés CTP_SDA → GPIO13, CTP_SCL → GPIO21, CTP_RST → GPIO4. Ha nincs külön resetvezeték, legyen a `TOUCH_RST_PIN` értéke `-1`. A CTP_INT szabadon maradhat.

Az érintővezérlő I²C-címe `0x38`. A rádió `/api/hardware` oldalán a `touch.status` értéke sikeres felismeréskor `ready`, a `touch.contacts` számláló pedig minden új érintésnél nő. Ellenőrizd a négy sarkot, és ha kell, korrigáld a tájolást a `TOUCH_OFFSET_ROTATION` értékével. Az enkóder és az IR párhuzamosan használható. Csak érintős építéshez állítsd az `ENCODER_COUNT` és a `HAS_IR` értékét 0-ra.

**Lejátszó.** Koppints egyszer a borítóra vagy a számadatokra az ikonsávhoz, kétszer a lejátszás indításához vagy leállításához. Suhints balra a következő, jobbra az előző adóhoz. Ezek a mozdulatok rögzített ikonsáv mellett is működnek.

Az ikonsávról léptethetsz az adók között, indíthatod vagy leállíthatod a lejátszást, és megnyithatod az állomáslistát, a hangerőt vagy a beállításokat. A borítóra koppintva vagy 8,5 másodperc tétlenség után visszatér a választott alsó nézet. A webes **Kezelőszervek → Érintés** menüben a két koppintás közötti idő 160–500 ms között állítható. Az alapérték 240 ms. Hosszabb időnél az ikonsáv is később jelenik meg.

**Megjelenés.** A fogaskerék alatt az **Alsó kijelzősáv** bal oldalán válassz kategóriát, majd a jobb oldalon koppints a kívánt nézetre. A **VU** három stílust kínál. A **Lejátszó → Vezérlőelemek** rögzíti az ikonsávot, a **Kikapcsolva** elrejti az alsó sávot.

A fogaskerékkel a témaszínt, az inverz kijelzőt és a beállított előlapi LED-et is eléred. A **Fényerő** csúszkái húzás közben előnézetet adnak és elengedéskor mentenek. A kijelzőn legalább 5% választható. **Időzített** módban a nappali és éjszakai szint külön állítható. A váltás időpontjait vagy a napkelte és napnyugta szerinti ütemezést a webfelületen adhatod meg.

**Hangerő egy mozdulattal.** Húzd az ujjad felfelé a borítón vagy a számadatokon a hangosításhoz, lefelé a halkításhoz. A VU vagy a spektrum oszlopai hangerősávvá alakulnak, jobb oldalon az aktuális százalékkal. A százalékra koppintva megnyílik a részletes hangerőnézet. Kikapcsolt alsó sávnál a borító vagy a logó a megszokott átmenettel helyet ad a hangerőnek, majd visszanő. Más alsó nézetek és a rögzített ikonsáv a beállítás után szintén visszatérnek.

A hangszóróikon külön megnyitja a részletes hangerőnézetet. A **− / +** egy lépést állít, a sávot vízszintesen húzhatod, a kis hangszóróval pedig némíthatsz vagy visszakapcsolhatod a hangot. Az enkóder vagy az IR hangerőkijelzésére koppintva is átveheted a vezérlést. Az állomáslistát függőleges húzással lapozhatod, a sorra koppintva indul az adó. Készenlétben az első érintés ébreszt.

Az első használatkor az LCD megmutatja a két érintési mozdulatot. Az útmutatót újra megnyithatod a webes **Kezelőszervek → Érintés** menüből. Egy mentett adó logóját az állomás sorában a **⋯ → Logó cseréje** művelettel választhatod ki. Több képet az állomáslista saját **⋯ → Logótár** menüjében tölthetsz fel.

A webfelületen indított LittleFS-frissítés megőrzi a beállításokat, az állomáslistát és a mentett állomáslogókat.

A Wi-Fi beállításakor adhatsz a rádiónak hálózati nevet. Például a `konyha-radio` névvel a `http://konyha-radio.local/` címen érhető el mDNS-t támogató helyi hálózaton. Üres mezőnél a készülék egyedi nevet kap. A nevet később a **Rendszer → Áttekintés → Hálózati név** alatt módosíthatod. Az IP-cím továbbra is használható.

![Kijelzőbeállítások LCD-előnézettel](.screenshots/live-display.jpg)

## Útmutatók

- Az LCD és a webfelület nyelve a **Rendszer → Áttekintés → Nyelv** menüben választható. Új nyelv felvételéhez egy fordítási fájl elég. [Fordítási útmutató](docs/languages.md)
- [Home Assistant beállítása](docs/home-assistant.md) · [Előlapi RGB-világítás](docs/front-led.hu.md)

## Képernyőképek

A webes képek működés közben készültek a rádióról. A galériában a fizikai LCD-ről készült fotók is láthatók.

<details>
<summary>További LCD-fotók és webes képernyőképek</summary>

| LCD-lejátszó képpel | LCD-állomásválasztó |
| --- | --- |
| ![LCD-lejátszó képpel](.screenshots/lcd/player2.jpg) | ![LCD-állomásválasztó](.screenshots/lcd/station_picker.jpg) |
| Hangerő | Állomáskezelő |
| ![LCD-hangerőnézet](.screenshots/lcd/volume.jpg) | ![Webes állomáskezelő](.screenshots/live-stations.jpg) |

</details>

## Licenc és támogatás

[GNU GPL v3](LICENSE) · [Külső függőségek és licencek](THIRD_PARTY_NOTICES.md)

Ha hasznosnak találtad a SimpleRadio projektet, meghívhatsz egy kávéra! <a href="https://ko-fi.com/zsoltsogorka" target="_blank" rel="noopener noreferrer"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Támogatás Ko-fi-n"></a><br>
Köszönöm!
