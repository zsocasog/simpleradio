# Előlapi LED

A **Megjelenés → LED → LED típusa és bekötése** részen
választható a LED típusa és bekötése. Az **Előlapi fény** főkapcsolója a gyűrűt és a logót együtt kapcsolja.
A firmware és a webcsomag frissítése egyaránt szükséges az új beállításokhoz.

- **Nincs LED** esetén a kijelölt hagyományos RGB-lábak kikapcsolt szintet kapnak.
- **Hagyományos RGB** módban a piros, zöld és kék csatorna külön GPIO-t használ.
  Közös katód és közös anód is választható.
- **WS2812 / WS2812B RGB** módban összesen 1–64 címezhető RGB pixel használható
  egy vagy két adatvezetéken. A két csoport színsorrendje közös.

A **LED hardver mentése** gomb egyben menti a típust, darabszámot, GPIO-kat,
polaritást és színsorrendet. A **Mégse** visszaállítja a mentett értékeket.
Mentés után külön gombbal indítható újra a rádió. Addig a korábbi bekötés
marad aktív. A hardver szerkesztését egy közben végzett fényerőmentés sem
menti el vagy törli.

Csak a firmware profiljában szabad GPIO-k választhatók. A kijelző, hangkimenet,
IR és engedélyezett enkóderek pinjeit, a memória, USB és bootstrappolás
pinjeit a lista kizárja. PWM esetén a három színhez külön GPIO kell.
Az [ESP32-S3-DevKitC-1 két kiadásán](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.1.html)
a beépített RGB LED a GPIO48 vagy a GPIO38 lábat használja. A jelenlegi profil mindkettőt
fenntartja. Ha a régi beállítás ezek egyikét használta aktív kimenetként, az előlapi fény
kikapcsolva indul. Válaszd ki újra a típust és a ténylegesen bekötött külső GPIO-t.

A LED használata, témaszín vagy egyedi szín, normál és készenléti fényerő
újraindítás nélkül változtatható. A fényerőcsúszkák egér/érintés felengedésekor,
billentyűzetnél Enterre vagy a mező elhagyásakor mentenek. Az **Előlapi fény** főkapcsoló mindkét zónát lekapcsolja.

## LED-gyűrű

A **Megjelenés → LED** fülön a gyűrű és a logó előnézete az aktuális beállításokat mutatja.
A gyűrűn annyi pont jelenik meg, ahány LED-et elmentettél a forgatógombhoz.
A **Használat közben** és a **Készenlétben** kapcsolóval külön engedélyezheted a világítást.
Használat közben választhatsz a téma színe és egy egyedi szín között, majd beállíthatod a fényerőt.

A **Megjelenés → Készenlét** fülön beállított idő leteltével mindkét zóna a készenléti beállítására vált.

- Ha bekapcsolod a **Szinkron a kijelzővel** kapcsolót, a gyűrű a kijelzővel együtt kialszik. Óra vagy halványított lejátszó mellett a színe megmarad, és külön állíthatod a készenléti fényerőt.
- Ha kikapcsolod, megjelenik a **Külön szín és fényerő** kapcsoló. Kikapcsolva megtartja a használat közben beállított fényt. Bekapcsolva saját színt és fényerőt választhatsz készenlétre, akár sötét kijelző mellé is.
- A **Készenlétben** kapcsoló kikapcsolásával a gyűrű sötét marad akkor is, ha a kijelzőn óra látható.

## Logó

A **LED-gyűrű** mezőbe a gyűrű saját LED-jeinek számát írd. A **Logó**
mezőbe a logót megvilágító LED-ek száma kerül.
Egy 12-es gyűrű és három további LED esetén a két érték 12 és 3.
A régi összesített darabszámot a webfelület automatikusan szétbontja.
Ha csak a gyűrűt használod, állítsd a logó darabszámát 0-ra.

A logó **Adatjel** mezőjében a bekötésnek megfelelő lehetőséget válaszd.

- **Gyűrű után (DOUT)** esetén a gyűrű kimenete adja a jelet a logó első LED-jének DIN bemenetére.
- **Külön GPIO** esetén a logó saját adatvezetéket kap a vezérlőtől. A gyűrű DOUT kimenete szabadon maradhat.
  A két adatvezetékhez különböző GPIO-kat válassz.

A **LED hardver mentése** után indítsd újra a rádiót, majd kapcsold be az **Előlapi fény** főkapcsolóját.

A **Logó** szakaszban a **Használat közben** és a **Készenlétben** kapcsoló csak a logót vezérli.

A **Szinkron a gyűrűvel** kapcsolót mindkét állapothoz külön állíthatod. Bekapcsolva a logó átveszi a gyűrű színét és fényerejét. A hangerőjelzés csak a gyűrűn látszik.
Kikapcsolt szinkron mellett a logóhoz saját színt és fényerőt választhatsz.

Ha éjjel csak a logót szeretnéd látni, engedélyezd a készenlétet a **Megjelenés → Készenlét** fülön,
és válaszd a kikapcsolt kijelzőt. A **Készenlétben** kapcsolót a gyűrűnél kapcsold ki, a logónál be.
A logó szinkronját kapcsold ki, majd válassz például meleg borostyánszínt 5% fényerővel.
Ébresztéskor visszatér a normál beállítás.

## Hangerőjelzés

Engedélyezd a gyűrűt használat közben, majd kapcsold be a **Hangerőjelzés** kapcsolót.

- Ha a **Folyamatos jelzés** ki van kapcsolva, a hangerő állítás után 3 másodpercig látható. Az előnézet 50%-os hangerőt mutat.
- Bekapcsolva a gyűrű már induláskor az aktuális hangerőt jelzi. Az előnézet is követi az értéket. 12 LED és 50% hangerő mellett például 6 LED világít. Némításkor a gyűrű kialszik. Ébresztés után az aktuális hangerőt mutatja tovább.

Mindkét mód a használat közben beállított színt és fényerőt használja.
A **Kezdő LED** és a **Fordított irány** újraindítás nélkül állítható. Egyetlen LED-nél a fényerő arányos a hangerővel.
Készenlétben a gyűrű a saját készenléti beállítását használja. A logó szinkronban is egyenletesen világít.

A GPIO vezérlőjelet ad: a tápellátást a konkrét LED/modul adatlapja szerint
kell kialakítani, szükség szerinti meghajtóval, ellenállással és
jelszintillesztéssel. Az ESP és a LED-táp földje közös legyen.

A szalag hardveres RMT-adóval, aszinkron módon működik. A kód nem vár a
küldés végére, a még használt puffert nem írja felül, és csak megváltozott kép esetén
küld új képet. A puffer egyszer, induláskor készül el. Összesen 64 RGB pixelnél
egy kimenethez 6148, kettőhöz 6152 bájt belső RAM kell a meghajtó saját foglalásán felül.
Külön kimenetnél a hangerőjelzés közben csak a gyűrűre megy új adat. Külön LED-feladat
és új hangelemzés nem indul. Inicializálási vagy küldési hiba csak a LED-et
tiltja le, a rádió működését nem.

A régi, hardverprofilból választott LED-típus és bekötés alapértelmezésként
megmarad, ha a mentett konfiguráció még nem tartalmaz LED-hardvermezőket.
Ha egy profilváltás miatt a mentett LED-bekötés érvénytelen lesz, a LED
kikapcsolva indul, a többi beállítás megmarad.

A vezérlési logika, színkódolás, puffer-élettartam és webes folyamat
automatikusan ellenőrizhető. A tényleges bekötés, áramfelvétel, megjelenő
színek és a 64 pixeles összeállítás fizikai próbát igényelnek.
