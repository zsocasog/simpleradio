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

1. A [hardware.ini](hardware.ini) fájlban állítsd be a bekötésednek megfelelő lábkiosztást és kijelzőprofilt. A [secrets.example.ini](secrets.example.ini) mintát másold át egy helyi `secrets.ini` fájlba.
2. PlatformIO-ban töltsd fel a firmware-t a `pio run -t upload`, a webfelületet pedig a `pio run -t uploadfs` paranccsal. Első telepítéskor mindkettő szükséges.
3. Az első beállításhoz csatlakozz a rádió **ESP32-WebRadio** hálózatához. A beállítóoldalon válassz nyelvet, majd csatlakoztasd a rádiót a saját Wi-Fi-hálózatodhoz. Később a webfelület **Rendszer → Szoftverfrissítés** oldalán frissíthetsz.

**Hardver.** Az egyenlőségjel után írd be az értékeket. A kapcsolóknál `true` jelenti a bekapcsolt, `false` a kikapcsolt állapotot. A `[radio]` részben választhatsz nyelvet, kijelzőt és kezelőszerveket. A többi részben a modulok feliratai mellé a megfelelő GPIO-szám kerül. Fordításkor a PlatformIO ellenőrzi a bekötést. Ha egy lábat két aktív eszköznél adtál meg, a hibaüzenet mindkét sort megnevezi. A firmware újrafordítása és feltöltése után lép életbe a módosítás.

**Kijelző.** Az MSP4031 modulhoz a `[radio]` részben válaszd a `display = ST7796` beállítást. Fekvő helyzetben az SD-nyílás felül van, ha `rotation = 3`, és alul, ha `rotation = 1`. A kijelző színinverziója és az érintés iránya automatikusan követi a kiválasztott profilt és a forgatást.

**Érintés.** FT6236/FT6336U esetén legyen `touch = true`. A kipróbált bekötés a `[touch]` részben `sda = 13`, `scl = 21`, `rst = 4`. Ha nincs külön CTP_RST vezeték, legyen `rst = -1`. A CTP_INT szabadon maradhat. Az `offset` alapértéke 0, ellenőrizd a négy sarkot. Az I²C-cím `0x38`, a rádió `/api/hardware` oldalán a `touch.status` értéke sikeres felismeréskor `ready`. Az enkóder és az IR párhuzamosan használható. Csak érintős rádióhoz válaszd az `encoders = 0` és a `remote = false` értékeket.

**Hangszín.** Koppints a fogaskerékre, majd a **Hangszín** gombra. A 3 és 10 sávos mód külön őrzi az értékeket. Húzd az oszlopot, vagy koppints a frekvenciára, majd a − vagy + gombbal állíts 1 dB-t. A rádió elengedéskor ment. Tízsávos módban a jobb felső gomb nyitja meg a gyári és a weben mentett saját hangzásokat. A Semleges görbe mind a tíz sávot nullázza.

**Gyorsgombok a weben.** A **Rendszer → Integrációk** lapon az elérhető LED, forgatógomb és távirányító beállításaihoz ugorhatsz.

**Lejátszó.** Koppints egyszer a borítóra vagy a számadatokra az ikonsávhoz, kétszer a lejátszás indításához vagy leállításához.

**Egyujjas suhintás.** Az alsó sávon nézetet, fölötte állomást válthatsz. Balra húzva a következőre, jobbra az előzőre lépsz. A kezdőpont számít. A kijelző alsó negyedében kikapcsolt sávnál és rögzített ikonoknál is működik a nézetváltás. Az ikonokra továbbra is koppintással adhatsz parancsot.

Az ikonsávról léptethetsz az adók között, indíthatod vagy leállíthatod a lejátszást, és megnyithatod az állomáslistát, a hangerőt vagy a beállításokat. A borítóra koppintva vagy 8,5 másodperc tétlenség után visszatér a választott alsó nézet.

A webes **Kezelőszervek** oldalon a rádió felszereltségétől függően az **Érintés**, a **Forgatógomb** és a **Távirányító** fül érhető el. Az **Érintés** fülön a két koppintás közötti idő 160–500 ms között állítható. Az alapérték 240 ms. Hosszabb időnél az ikonsáv is később jelenik meg.

**Megjelenés.** A fogaskerék alatt az **Alsó kijelzősáv** bal oldalán válassz kategóriát, majd a jobb oldalon koppints a kívánt nézetre. A **VU** három stílust kínál. A **Lejátszó → Vezérlőelemek** rögzíti az ikonsávot, a **Kikapcsolva** elrejti az alsó sávot.

A fogaskerékkel a témaszínt, az inverz kijelzőt és a beállított előlapi LED-et is eléred. A **Fényerő** csúszkái húzás közben előnézetet adnak és elengedéskor mentenek. A kijelzőn legalább 5% választható. **Időzített** módban a nappali és éjszakai szint külön állítható. A váltás időpontjait vagy a napkelte és napnyugta szerinti ütemezést a webfelületen adhatod meg.

**Hangerő a lejátszón.** Húzd felfelé vagy lefelé az ujjad a borítón vagy a számadatokon, vagy koppints az ikonsáv hangszórójára. A borító a helyén marad, a cím és az előadó helyén megjelenik a százalék és a három gomb. A VU vagy a spektrum oszlopai jelzik a hangerőt, a fénycsillanás követi a változást. Kikapcsolt alsó sávnál a borító vagy a logó átmenetileg kisebb lesz.

**Kétujjas gesztusok.** A lejátszón tedd le mindkét ujjad közel egyszerre, egymástól kis távolságra. Ha az ikonsáv látszik, a gombok fölött kezdd a mozdulatot.

| Mozdulat | Eredmény |
|---|---|
| Rövid koppintás két ujjal | Némítás vagy az előző hangerő visszaállítása |
| Húzás két ujjal fel vagy le | Fényerő állítása. Elengedéskor a kézi vagy az éppen aktív nappali, illetve éjszakai szintet menti a rádió. |
| Tedd két ujjad egymás mellé, majd suhints balra vagy jobbra | Következő vagy előző alsó nézet. A VU-stílusok is külön választhatók. |

Az `/api/hardware` oldalon a `touch.pairedFrames` a két érintési pontot tartalmazó mintákat számolja. A `touch.lastPair` az utolsó kétujjas mozdulat eredményét vagy az elutasítás okát mutatja. Ha a suhintás elején a második ujjad is a kijelzőre ér, a két ujj együttes mozgása már az alsó nézetet válthatja. A megkezdett hangerőállítást a második ujj letétele megszakítja.

A **− / +** gombokra koppintva egy lépést állíthatsz, nyomva tartva folyamatosan változik a hangerő. A hangerősávot vízszintesen is húzhatod. A középső hangszóróval némíthatsz, újabb koppintással visszaáll a halványan jelzett hangerő. Az utolsó állítás után az eredeti nézet automatikusan visszatér. Ez az enkóder, a távirányító és a web használatakor 2 másodperc, érintésnél 3, az ikonsávról megnyitva 5 másodperc. A borítóra koppintva előbb is bezárhatod. Készenlétben az első érintés ébreszt.

Az **Állomások** nézet közepén a kijelölt adó látszik, felette és alatta a szomszédai. A kis spektrum jelzi, melyik szól. Húzd felfelé a listát a következő adóhoz, lefelé az előzőhöz. Bármelyik sorra koppintva elindíthatod az adót. A lejátszóhoz a vissza nyíllal térhetsz vissza, vagy várj 20 másodpercet.

Az LCD ötlapos útmutatója az alsó sávban mutatja az egy- és kétujjas mozdulatokat. Amíg nyitva van, a sávon a nyilakkal vagy oldalra húzva lapozhatsz. Az **×** bezárja a súgót, a webes **Kezelőszervek → Érintés** menüből pedig újra megnyithatod.

Az állomás sorában válaszd a **⋯ → Logó cseréje** vagy a **Szerkesztés** lehetőséget. A **Logótár** bélyegképei közül koppintással választhatsz, a kijelölt képet pipa jelöli. Nyolcnál több kép esetén fájlnévre is kereshetsz. A feltöltés ikon új képeket ad a tárhoz, de az állomás logója csak a **Mentés** gombbal változik meg. Kézzel is megadhatsz egy útvonalat vagy URL-t.

**Hang → Hangszín.** A tíz oszloppal 31 Hz és 16 kHz között, sávonként ±12 dB tartományban állíthatod a hangszínt. Húzás közben hallod a változást, elengedéskor a rádió menti a beállítást. Egy oszlopra kétszer koppintva visszaáll a 0 dB. A kiemelésekhez a rádió automatikusan csökkenti a bemeneti szintet, így egyes hangzások halkabbnak tűnhetnek. A műsor mintavételi frekvenciájának felét elérő sávok kimaradnak.

Válassz a nyolc gyári hangzás közül, vagy a **Mentés másként** gombbal ments el legfeljebb tíz saját hangzást a rádión. A ceruzával felülírhatod vagy törölheted a mentést. Az eredeti háromsávos EQ külön megőrzi a beállításait. A korábbi MQTT `eq` parancs erre a módra vált. A csatornákat és a hangerőgörbét a **Hangkimenet**, az indítást és az újracsatlakozást a **Lejátszás** fülön találod.

**Megjelenés.** A **Lejátszó** fülön a borító, az alsó sáv és a színek, a **Fényerő** alatt a kijelző fényereje és ütemezése, a **Készenlét** alatt az inaktív kijelző és az óra állítható. Az **Elrendezési előnézet** a spektrumot és mindhárom VU-stílust közös mintaritmussal mutatja be, leállított rádiónál is. Az **Állomásnév** alsó sávban a hosszú nevek lassan oda-vissza gördülnek, a két végén 1,4 másodperces szünettel.

A **LED** fülön állíthatod az előlapi fény színét, fényerejét és a hangerőjelzést. Ha még nincs beállított LED, a **LED típusa és bekötése** rész nyitva vár. A bekötés módosítását külön kell menteni, és újraindítás után lép életbe.

A WS2812-es világításnál a **LED-gyűrű** és a **Logó** részen külön add meg a LED-ek számát. A logó adatjele jöhet a gyűrű DOUT kimenetéről vagy külön GPIO-ról. Ha csak a gyűrűt használod, a logóhoz adj meg 0-t. A logó alapból a gyűrű színét és fényerejét követi, hangerőállításkor is egyenletesen világít. A gyűrű a hangerőt három másodpercig vagy folyamatosan jelezheti. A gyűrűhöz és a logóhoz külön előnézet tartozik. Mindkettőnek saját színt és fényerőt állíthatsz be használat közben és készenlétben, akár kikapcsolt kijelző mellett is.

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
| Korábbi hangerőnézet | Állomáskezelő |
| ![LCD-hangerőnézet](.screenshots/lcd/volume.jpg) | ![Webes állomáskezelő](.screenshots/live-stations.jpg) |

</details>

## Licenc és támogatás

[GNU GPL v3](LICENSE) · [Külső függőségek és licencek](THIRD_PARTY_NOTICES.md)

Ha hasznosnak találtad a SimpleRadio projektet, meghívhatsz egy kávéra! <a href="https://ko-fi.com/zsoltsogorka" target="_blank" rel="noopener noreferrer"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Támogatás Ko-fi-n"></a><br>
Köszönöm!
