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

**Lejátszó.** Koppints egyszer a borítóra vagy a számadatokra az ikonsávhoz, kétszer a lejátszás indításához vagy leállításához.

**Egyujjas suhintás.** Az alsó sávon nézetet, fölötte állomást válthatsz. Balra húzva a következőre, jobbra az előzőre lépsz. A kezdőpont számít. A kijelző alsó negyedében kikapcsolt sávnál és rögzített ikonoknál is működik a nézetváltás. Az ikonokra továbbra is koppintással adhatsz parancsot.

Az ikonsávról léptethetsz az adók között, indíthatod vagy leállíthatod a lejátszást, és megnyithatod az állomáslistát, a hangerőt vagy a beállításokat. A borítóra koppintva vagy 8,5 másodperc tétlenség után visszatér a választott alsó nézet.

A webes **Kezelőszervek** oldalon a rádió felszereltségétől függően az **Érintés**, a **Forgatógomb** és a **Távirányító** fül érhető el. Az **Érintés** fülön a két koppintás közötti idő 160–500 ms között állítható. Az alapérték 240 ms. Hosszabb időnél az ikonsáv is később jelenik meg.

**Megjelenés.** A fogaskerék alatt az **Alsó kijelzősáv** bal oldalán válassz kategóriát, majd a jobb oldalon koppints a kívánt nézetre. A **VU** három stílust kínál. A **Lejátszó → Vezérlőelemek** rögzíti az ikonsávot, a **Kikapcsolva** elrejti az alsó sávot.

A fogaskerékkel a témaszínt, az inverz kijelzőt és a beállított előlapi LED-et is eléred. A **Fényerő** csúszkái húzás közben előnézetet adnak és elengedéskor mentenek. A kijelzőn legalább 5% választható. **Időzített** módban a nappali és éjszakai szint külön állítható. A váltás időpontjait vagy a napkelte és napnyugta szerinti ütemezést a webfelületen adhatod meg.

**Hangerő egy mozdulattal.** Húzd az ujjad felfelé a borítón vagy a számadatokon a hangosításhoz, lefelé a halkításhoz. A VU vagy a spektrum saját oszlopai jelzik a hangerőt. A cím és az előadó helyén rövid időre a **Hangerő** felirat, alatta a hangszóróikon és a százalékos érték látszik. A százalékra koppintva megnyílik a részletes hangerőnézet. Kikapcsolt alsó sávnál a borító vagy a logó a megszokott átmenettel helyet ad a hangerőnek, majd visszanő. Más alsó nézetek és a rögzített ikonsáv a beállítás után szintén visszatérnek.

**Kétujjas gesztusok.** A lejátszón tedd le mindkét ujjad közel egyszerre, egymástól kis távolságra. Ha az ikonsáv látszik, a gombok fölött kezdd a mozdulatot.

| Mozdulat | Eredmény |
|---|---|
| Rövid koppintás két ujjal | Némítás vagy az előző hangerő visszaállítása |
| Húzás két ujjal fel vagy le | Fényerő állítása. Elengedéskor a kézi vagy az éppen aktív nappali, illetve éjszakai szintet menti a rádió. |
| Tedd két ujjad egymás mellé, majd suhints balra vagy jobbra | Következő vagy előző alsó nézet. A VU-stílusok is külön választhatók. |

Az `/api/hardware` oldalon a `touch.pairedFrames` a két érintési pontot tartalmazó mintákat számolja. A `touch.lastPair` az utolsó kétujjas mozdulat eredményét vagy az elutasítás okát mutatja. Ha a suhintás elején a második ujjad is a kijelzőre ér, a két ujj együttes mozgása már az alsó nézetet válthatja. A megkezdett hangerőállítást a második ujj letétele megszakítja.

A hangszóróikon külön megnyitja a részletes hangerőnézetet. A **− / +** egy lépést állít, a sávot vízszintesen húzhatod, a kis hangszóróval pedig némíthatsz vagy visszakapcsolhatod a hangot. Az enkóder vagy az IR hangerőkijelzésére koppintva is átveheted a vezérlést. Az állomáslistát függőleges húzással lapozhatod, a sorra koppintva indul az adó. Készenlétben az első érintés ébreszt.

Az LCD ötlapos útmutatója az alsó sávban mutatja az egy- és kétujjas mozdulatokat. Amíg nyitva van, a sávon a nyilakkal vagy oldalra húzva lapozhatsz. Az **×** bezárja a súgót, a webes **Kezelőszervek → Érintés** menüből pedig újra megnyithatod.

Az állomás sorában válaszd a **⋯ → Logó cseréje** vagy a **Szerkesztés** lehetőséget. A **Logótár** bélyegképei közül koppintással választhatsz, a kijelölt képet pipa jelöli. Nyolcnál több kép esetén fájlnévre is kereshetsz. A feltöltés ikon új képeket ad a tárhoz, de az állomás logója csak a **Mentés** gombbal változik meg. Kézzel is megadhatsz egy útvonalat vagy URL-t.

**Hang → Hangszín.** A tíz oszloppal 31 Hz és 16 kHz között, sávonként ±12 dB tartományban állíthatod a hangszínt. Húzás közben hallod a változást, elengedéskor a rádió menti a beállítást. Egy oszlopra kétszer koppintva visszaáll a 0 dB. A kiemelésekhez a rádió automatikusan csökkenti a bemeneti szintet, így egyes hangzások halkabbnak tűnhetnek. A műsor mintavételi frekvenciájának felét elérő sávok kimaradnak.

Válassz a nyolc gyári hangzás közül, vagy a **Mentés másként** gombbal ments el legfeljebb tíz saját hangzást a rádión. A ceruzával felülírhatod vagy törölheted a mentést. Az eredeti háromsávos EQ külön megőrzi a beállításait. A korábbi MQTT `eq` parancs erre a módra vált. A csatornákat és a hangerőgörbét a **Hangkimenet**, az indítást és az újracsatlakozást a **Lejátszás** fülön találod.

**Megjelenés.** A **Lejátszó** fülön a borító, az alsó sáv és a színek, a **Fényerő** alatt a kijelző fényereje és ütemezése, a **Készenlét** alatt az inaktív kijelző és az óra állítható. Az **Állomásnév** alsó sávban a hosszú nevek lassan oda-vissza gördülnek, a két végén 1,4 másodperces szünettel.

A **LED** fülön állíthatod az előlapi fény színét, fényerejét és a hangerőjelzést. Ha még nincs beállított LED, a **LED típusa és bekötése** rész nyitva vár. A bekötés módosítását külön kell menteni, és újraindítás után lép életbe.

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
