# Mini Skidi V3.1 – kézi motor-smoke teszt

Az alapértelmezett firmware USB-s vagy közvetlen telefonos BLE-konzolról vezérli a bal és
jobb hajtómotort, a kart, a kanál- és a villaszervót. A monitor módban elérhető
a **nyers TCP** konzol, az UDP-hibamonitor és az OTA. Bekapcsoláskor nincs automatikus
mozgás vagy szervó-PWM; a GPIO1/0 szervójel LOW. A LED nem inicializálódik.

## Fordítás és ellenőrzés

A `platformio.ini` az eredeti pioarduino **55.03.38-1** kiadás URL-jét rögzíti,
Arduino-ESP32 **3.3.8** maggal; nem függ egy kézzel átírt helyi platformverziótól.
A BLE-fordítás az eredeti OTA-partíciót használja. A kisebb firmware-képhez
kikapcsolja az Arduino core saját naplóit és a C++ kivételkezelést a fordított
forrásokban. A firmware konzol- és UDP-diagnosztikája elérhető.

```sh
~/.platformio/penv/bin/pio run -e esp32-c3-supermini-ble -e esp32-c3-supermini-ble-ota -e esp32-c3-supermini-smoke -e esp32-c3-supermini-ota
python3 test/run_smoke_tests.py
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s test -p monitor_test.py
```

A hostteszt a tényleges `src/main.cpp` parserét és motorlogikáját fordítja C++17-tel,
helyettesített platform-I/O-val, AddressSanitizer/UndefinedBehaviorSanitizer mellett.
Ellenőrzi a sorvégeket, hibás bemenetet, szervóimpulzusokat és kölcsönös kizárást,
rámpát, timeoutot, ismételt parancsokat,
időszámláló-túlcsordulást, faultot, LEDC-hibákat, a `level` statikus szintpróbát,
a pad-visszaolvasást, a WiFi/OTA/TCP kezelési sorrendet, valamint a BLE-s impulzuskorlátot,
a STOP elsőbbségét és a korábbi BLE-munkamenet parancsainak eldobását, valamint az eseménynaplót
(gyűrű, flash-mentés csak nyugalomban, `log prev/clear/save`, hibás blob figyelmen kívül hagyása). A BLE-s
firmware buildjében a monitor mód indítása, leállítása és az OTA-val való kölcsönös kizárás is fut.
Az ideiglenes fordítási fájlokat automatikusan eltávolítja. A build és a hostteszt
nem igazolja a bekötést, a fizikai PWM-jelet, a nyomatékot vagy a hardver mozgását;
a hoszton a pad-szint is szimulált érték.

USB-s feltöltés és konzol (a portot előbb a `pio device list` paranccsal ellenőrizd):

```sh
~/.platformio/penv/bin/pio run -e esp32-c3-supermini-ble -t upload --upload-port /dev/cu.usbmodem101
~/.platformio/penv/bin/pio device monitor -p /dev/cu.usbmodem101 -b 115200 --echo
```

## Konzolparancsok

USB-n és TCP-n az Enter küldi a parancsot. A **CR, LF és CRLF** egyaránt elfogadott.
A kis- és nagybetű egyenértékű, a Backspace és a Delete törli az utolsó karaktert.
A sor legfeljebb 95 karakteres. Bináris/NUL/Telnet-vezérlőbájt vagy túl hosszú sor
globális STOP-ot okoz, és a firmware eldobja a teljes sort a következő sorvégig.
A nyers TCP-konzolhoz az `nc` használható.

```text
motor left forward
motor right reverse
motor arm up
motor left forward 20 500
motor right reverse 100 1000
motor arm up 100 2000
motor arm down 20 1500
level arm up
level arm up 5000
level left forward 3000
stop left
stop right
stop arm
stop all
status
help
log
log prev
log clear
log save
```

| Motor | Alapérték | Maximum |
|---|---|---|
| Bal / jobb hajtás | 100%, 500 ms | 100%, 1000 ms |
| Kar | 100%, 1000 ms | 100%, 3000 ms |

A felhasználó megerősítette, hogy minden beépített DC-motor 6 V-os; a meglévő
motortáp 5 V. A 100% duty a rendelkezésre álló teljes meghajtást kéri, nem emeli
a tápfeszültséget. Számok nélkül is 100% az alapérték; kisebb duty explicit megadható.

A hajtásnál egy opcionális szám a duty, kettő a duty és az időtartam. A karhoz
vagy egyik számot se add meg, vagy mindkettőt. Nulla időtartam nem engedélyezett.

**Futó motor új indítási vagy irányváltási parancsot nem fogad:** az eredeti impulzus
határideje nem hosszabbodik. Leállás után ugyanaz a motor 1000 ms pihenőt tart;
csak ezután fogad új parancsot. Az irányváltáshoz előbb állítsd le a motort, várd
ki a pihenőt, majd adj új parancsot. A külön motorok egymástól függetlenek.

## Szervók: kanál és villa

```text
servo bucket 90
servo bucket off
servo fork 90
servo fork off
servojog 50 -20
servocal bucket min
stop all
```

`bucket`: MG90S, GPIO1; `fork`: SG90, GPIO0 (2026-12-07 előtt GPIO20/21). A `servo bucket <szög>` kiadható szoftveres
szöge **0–180°**, a `servo fork <szög>` szöge **0–90°** (a 90° feletti villaszöget a
firmware elutasítja; a határ az `include/smoke_config.hpp` `FORK_MAX_ANGLE` értéke).
Egy parancs legfeljebb **1000 ms-ig** ad jelet, utána automatikusan leválasztja;
ugyanaz a szervó új parancs előtt 1000 ms pihenőt tart. Futó parancs nem hosszabbítható
ismétléssel. Egyszerre egy szervó próbálható; a szervók és a DC-motorok párhuzamosan
működhetnek. A `stop all` minden DC-motort leállít
és mindkét szervójelet leválasztja. A `servo ... off` mindig kérhető.

Az **első cél azonnali pozícióparancs**, mert a mechanikai helyzet ismeretlen; az első
mozgás rámpája nem garantált. Később a firmware az utolsó kiadott jelből 500 ms alatt
rámpáz az új célhoz. Ez becsült parancsérték, nincs szög-visszamérés; kikapcsolt jel
mellett a mechanika elmozdulhat. A jel leválasztása **nem tápmegszakítás**, és nem
garantál tartónyomatékot vagy annak megszűnését.

### Motorjoystick: `drivejog` és a webalkalmazás

```text
drivejog <left%> <right%> <arm%>
```

A három előjeles százalék (−100…100) a bal lánctalpat, a jobb lánctalpat és a kart
vezérli; a firmware 300 ms frissítés nélkül mindhármat leállítja. A PWA-ban a
kétdimenziós hajtásjoystick arcade keverést használ, a külön függőleges karjoystick
pedig a kart mozgatja. A hajtás teljesítménye a 8%-os holtsáv fölött lineárisan
nő 35–100% duty között, 1%-os felbontással; a megállás és a 35%-os indulóminimum
között továbbra is ugrás van. A négy főirány körüli ±10°-os sáv kitérésnagyságtól
független: előre/hátra azonos, jobbra/balra ellentétes, azonos nagyságú parancsot
kap a két lánctalp. Ezekben a sávokban a teljesítményt a középtől mért távolság adja,
legfeljebb 100%-ig. A sávokon kívül az eredeti arcade keverés és motoronkénti
holtsáv érvényes; az ellenkező irányba hajtó belső lánctalp megáll. A szektorhatáron
emiatt továbbra is lehet teljesítményugrás, különösen a helyben fordulásból kilépve.
A kar saját, 40%-os indulóminimuma és a szervók beállításai változatlanok.
Tartsd a joystickot: az app körülbelül 100 ms-onként frissít, elengedéskor egyszer
nullát küld. A szervó- és motorjoystickek **egyszerre is használhatók** (2026-12-07 óta a
firmware sem tiltja; LEDC-keret: legfeljebb 3 motor- + 2 szervócsatorna a 6-ból, 2 időzítő).
A két parancsfolyam egy közös, sorba állított BLE-írási soron megy, mert a Web Bluetooth
egyszerre csak egy GATT-írást enged; a STOP megvárja a folyamatban lévő írást, eldobja a
várakozókat, és `stop all`-t küld. Az előre/hátra tengely szoftveresen fordított
(`DRIVE_FORWARD_INVERTED = true` a `webapp/dist/ble.mjs`-ben), mert a bekötés miatt a
joystick előre hátrafelé vitte a robotot.
A fizikailag tükrözött jobbra/balra fordulást a webapp külön korrigálja
(`DRIVE_TURN_INVERTED = true` ugyanebben a fájlban): a vízszintes tengely előjele
a keverés előtt megfordul, így a kanyar és a helyben fordulás egyaránt korrigált.
A joystick képernyőn követett iránya és az előre/hátra tengely ettől nem változik.

**Elrendezés.** Bal szélen a hajtásjoystick, közvetlenül mellette a kar függőleges
joystickja, jobb szélen a kanál és a villa. Fent a kapcsolódás és az állapot, a két
joystickcsoport között a STOP. Alatta görgethető részen nyithatók le a célszög-mezők,
a diagnosztika és a súgó. A telepített PWA fekvő tájolást kér, álló böngészőablakban
pedig a webapp fekvő nézetbe fordítja a kezelőfelületet. A telefont mindkét irányba
fordítsd el az oldal frissítése nélkül. Ellenőrizd a joystickok méretezését és irányát.

A PWA Kalibrálás szekciója és a régi időzített motorgombok eltávolítva; a firmware `servocal`
konzolparancsa megmarad, de a határokat 2026-12-07-én alapértékre állítottuk (lásd lent).

### Lassú, joystickszerű vezérlés: `servojog`

```text
servojog <bucket> <fork>
```

Két előjeles egész szám, **−100…100**, a maximális szögsebesség százaléka: a `+` növeli,
a `−` csökkenti a szöget, a `0` tartja a helyzetet. A kitérés a szögsebességet adja
(nagyobb kitérés = gyorsabb), de 100%-on is csak **60 °/s** (`SERVO_JOG_MAX_DPS`,
a firmware-ben kényszerített felső korlát). Pontosan két szám kell; nem egész vagy
tartományon kívüli érték elutasítva, változtatás nélkül. USB-ről és BLE-ről egyaránt
elfogadott; a `servo` parancs 500 ms-os rámpája helyett ez lassú, folyamatos mozgás.
A százalék a **célsebesség**: a tényleges sebesség ehhez gyorsuláskorláttal (simítva) közelít.

* A szervónak nincs visszajelzése: a firmware a **becsült szöget** integrálja
  (`last signal=…` a `status`-ban, formátuma változatlan), és a kanál 0–180°,
  a villa 0–90° határán megáll; a határnál a kitérés mellett is ott marad.
* **Simított sebesség:** a tényleges szögsebesség a célsebességet legfeljebb
  `SERVO_JOG_ACCEL_DPS2` = **240 °/s²** gyorsulással követi, gyorsításkor, lassításkor és
  irányváltáskor egyaránt (0 → 60 °/s: 0,25 s; előjelváltás −60 ↔ +60 °/s: 0,5 s, a nullán át).
  Mozgás közben egy új `servojog` csak a célsebességet változtatja, a becslés folytonos.
  Határnak ütközve a sebesség 0, és a határról is nulláról indulva gyorsul el visszafelé.
  Egész számokkal számol, a milli-fok alatti maradékot megtartja, a `millis()` átfordulása
  nem okoz hibát.
* **Holtjáték-barát jelfrissítés:** a szervó a PWM-kitöltést csak akkor kapja meg, ha az
  legalább `SERVO_JOG_MIN_STEP_COUNTS` = **2 LEDC-számláló** (~2,4 µs, ~0,4°) távolságra van az
  utoljára kiírt értéktől. (Egy ideig 16 volt, ~19,5 µs ≈ 3,5°: lassú mozgásnál ugrás–szünet–ugrás
  lett belőle, ez okozta a darabos mozgást; 2026-12-07-én visszavéve.) Ha a sebesség 0-ra ért, vagy a végállás határt ért,
  a pontos végértéket írja ki, így a tartott helyzet pontos. A becsült szög mindvégig
  milli-fok pontosságú; 0% célnál a tartott szervó nem sodródik és nem ír újra.
* **Két határidő, az utolsó elfogadott `servojog`-tól számítva** (a `0` is frissít és tartja a
  helyzetet; a frissítés nem ír ki semmit):
  * **Sebesség-holtember** `SERVO_JOG_HOLD_MS` = **500 ms**: ha ennyi ideig nem érkezik
    frissítés, a célsebesség 0 lesz, és a sebesség a fenti gyorsulással lecsengve megáll
    (soha nem „megy tovább”). A jel ilyenkor **bekapcsolva marad** és tartja a helyzetet.
  * **Helyzettartás** `SERVO_JOG_IDLE_RELEASE_MS` = **550 ms** (2026-12-07 előtt 3000 ms): az
    utolsó elfogadott parancs után 550 ms-mal a jel **leválik** (duty 0, detach, láb LOW; nem
    tápmegszakítás). Elengedéskor az app `0 0`-t küld: legfeljebb 250 ms lecsengés + 300 ms
    tartás. A hosszú tartás alatt a villa zúgott; ez volt az „elengedés után sem áll meg” tünet.
    Ha a kapcsolat menet közben akad, a jel a holtember-lecsengés vége előtt leválik; impulzus
    nélkül a szervó ott áll meg, ahol van.
    Kiírás csak indításkor és leváláskor van: `JOG bucket engaged`,
    `JOG bucket released at 123.4 deg`. Egy 550 ms-on belüli újabb `servojog` (akár `0 0`)
    újraindítja a számlálót, és ugrás nélkül folytatja ugyanabból a pulzusból.
  * A gomb elengedésekor ezért elég `0 0`-t küldeni; az eddigi „az utolsó értékkel
    folytatódik” viselkedés megszűnt. Ha a kliens a helyzetet 3 s-nál tovább akarja
    tartani, 200 ms-onként küldjön `servojog 0 0`-t (az app oldali életjel).
  * **Azonnali leválás** marad: `stop all`, `servo <név> off`, BLE-kapcsolatvesztés,
    monitor-átmenet, fault/LEDC-hiba, OTA és WiFi-kiesés; ezek a tartást nem várják meg.
* Leválás után a fizikai helyzet **ismeretlen** (nincs tartónyomaték-garancia, a mechanika
  elmozdulhat); a becslés megmarad, az újraindítás ugyanabból a becsült szögből kezdődik,
  **ugrás és az 1 s pihenő nélkül**. A sima `servo <név> <szög>` parancs 1 s pihenője marad.
* **Első jog bekapcsolás után:** amíg nincs becslés, az első elfogadott `servojog`
  közvetlenül kiírja a kezdőbecslést (kanál 90°, villa 45°; `BUCKET_JOG_START_ANGLE`,
  `FORK_JOG_START_ANGLE`). Mivel nincs visszajelzés, ilyenkor a valódi szervó **egyszer
  megugorhat** ehhez a szöghez, a saját sebességével. Erre a gombot óvatosan indítsd.
* Egy tengelyre küldött kitérés (a másik `0`) a leválasztott másik szervót **nem** indítja el.
* A szokásos őrök érvényesek: fault, LEDC-hibaretesz, OTA, monitor-átmenet;
  a `servojog` DC-motor mellett is használható, de sima `servo <név> <szög>` nem indul,
  amíg az adott szervó aktív. A `stop all`, `servo <név> off`, DRV8833-fault,
  OTA, monitor-kérés és BLE-kapcsolatvesztés azonnal leállítja a jogot és törli a sebességet.
  BLE-ről indított jog kapcsolatvesztéskor azonnal leáll (a tartott helyzet is BLE-mozgásnak számít);
  a sebesség-holtember (500 ms) megegyezik a BLE-korláttal, a helyzettartás 3 s-ig
  a `ble_console` módosítása nélkül, csak a `main.cpp`-ban valósul meg.

### Végállás-kalibráció: `servocal`

> **2026-12-07:** a kalibrált határokat töröltük (`servocal bucket reset`, `servocal fork reset`;
> most kanál 0–180°, villa 0–90°), és az app már nem kalibrál. A határok „elcsúsztak”, mert a
> firmware a szöget csak becsli (nincs visszajelzés): ha a szervó terhelés alatt lassabb a
> becsültnél, a becslés elszalad. A fizikai végállás túlhajtásának elkerülése a kezelő felelőssége.
> A parancs a konzolon megmaradt.

```text
servocal <bucket|fork> min
servocal <bucket|fork> max
servocal <bucket|fork> reset
servocal
```

**Miért kell?** A szervóknak nincs pozíció-visszajelzésük: a firmware csak egy *becsült*
szöget integrál (a `status` `last signal=…` értéke), nem méri a tényleges állást. A
`BUCKET_*`/`FORK_*` szoftveres határ (kanál 0–180°, villa 0–90°) fordítási idejű
feltételezés. A valódi mechanika a határ előtt megállhat; ilyenkor a szervó a
rudazat ellen „erőlködik”, és a becslés elszakad a valóságtól. A csúszás, a
nekifeszülés vagy a kihagyott lépés **nem észlelhető**, a becslés ezért akkor sem javul
meg, ha a kar nem jut el odáig, ahová a firmware szerint eljutott. A kalibráció csak a
határt teszi valósághoz közelivé, a pozíciót nem méri.

**Menet (szervónként, a kanálra és a villára külön):**

1. A szervók nem lehetnek foglaltak: nem futhat DC-motor, és nem lehet folyamatban
   sima `servo <név> <szög>` parancs (ld. az őröket lent).
2. Indíts lassú jogot a kívánt irányba (`servojog …`, vagy a webalkalmazás joystickje).
   Az első jognál a becslés a kezdőszögről indul (kanál 90°, villa 45°), a valódi
   szervó ilyenkor egyszer megugorhat, ezért az indulás utáni helyzettől függetlenül
   óvatosan kezdj.
3. Figyeld a mechanikát, és amint a **fizikai végállásnál** megáll (vagy a szervó
   erőlködni kezd), a jog közben — a szervó még be van kapcsolva — add ki:
   `servocal bucket min` (az alsó végállásnál) vagy `servocal bucket max` (a felsőnél),
   villára `fork`-kal. A `servocal` jog közben **megengedett**, ez a szokásos használat.
4. A firmware az **aktuális becsült szöget** (egész fokra kerekítve) menti, a végálláshoz
   képest **2°-kal befelé húzva** (`SERVO_CAL_MARGIN_DEG`): `min` = becslés + 2°,
   `max` = becslés − 2°. Így a szervó a végállástól biztonságos távolságra marad. A
   becslés azonnal az új tartományba lesz szorítva (legfeljebb a 2°-os ugrás), és ha a
   jel be van kapcsolva, a szervó át is veszi. Egy elfogadott változtatás pontosan egy
   sort ír ki, pl. `CAL bucket min=12` vagy `CAL fork max=88`.
5. Ismételd meg a másik végállásra. A `status` kiírja az érvényes határokat:
   `  servo limits: bucket 2..178 (calibrated), fork 0..90 (default)`; a `(calibrated)` azt
   jelenti, hogy az adott szervó határa eltér a fordítási idejű alapértéktől. A paraméter
   nélküli `servocal` ugyanezt a sort írja ki, és semmit sem változtat.
6. Ellenőrzés: ezután a `servo <név> <szög>` és a `servojog` is csak a kalibrált tartományt
   használja; a két határ közé nem eső szög „angle outside this servo's calibrated
   limits” hibával elutasított.

**Elutasítás (nincs változás, nincs flash-írás):**

* Nincs becslés (a szervó még nem mozgott): `position unknown; move the servo first`.
  Előbb mozgasd meg (jog vagy `servo`), utána kalibrálj.
* A kapott határ kívül esne az **abszolút határokon** (kanál 0–180°, villa 0–90°;
  ezek a `smoke_config.hpp` `*_MIN_ANGLE`/`*_MAX_ANGLE` értékei, és a kalibráció soha
  nem engedi túllépni őket), vagy `min` ≥ `max`, vagy a két határ közti tartomány
  **kisebb 10°-nál** (`SERVO_CAL_MIN_SPAN_DEG`).
* Futó DC-motor, a szervón folyamatban lévő sima `servo <szög>` parancs, OTA,
  DRV8833-fault, LEDC-hibaretesz vagy monitor-átmenet közben.

**Mentés és visszaállítás:**

* A határok **újraindítás után is megmaradnak**: az ESP32 NVS-ében (Arduino `Preferences`,
  névtér `skidical`, kulcsok `bucketMin`, `bucketMax`, `forkMin`, `forkMax`, `uint8_t`).
  A firmware induláskor egyszer tölti be őket, még a szervók használata előtt;
  az érvénytelen tárolt érték (abszolút tartományon kívüli, `min` ≥ `max`, 10°-nál
  kisebb tartomány, hiányzó kulcs) helyett az alapérték marad. A flash-ba csak egy
  elfogadott `min`/`max`/`reset` ír (ritka, kézi művelet); ha az írás sikertelen, a határ
  az aktuális indításig érvényes, és a sor `(not saved)` megjegyzést kap.
* `servocal bucket reset` (vagy `fork`): visszaállítja a fordítási idejű alapértékeket
  és törli a tárolt kulcsokat; kiírás: `CAL bucket reset`. A becslés nem változik, csak a
  határok tágulnak.
* A kezdőbecslések (kanál 90°, villa 45°) az első jogkor a mindenkori határok közé
  szorulnak, ha a kalibrált tartományon kívül esnének.
* Újrakalibrálás után érdemes ellenőrizni a mechanikát: a kalibrált határ is csak becslés,
  mert a szervó a kikapcsolt jel alatt elmozdulhat, és a csúszás nem látszik.

PWM: 50 Hz, 14 bit. A core 3.3.8 frekvencia/felbontás alapján külön LEDC-timert
választ a 20 kHz-es DC-jeltől. Szervónként külön kalibrálható a `BUCKET_*` és `FORK_*`
szöghatár és impulzushossz az `include/smoke_config.hpp` fájlban. Az alap 1000–2000 µs
impulzusskála változatlan: 0° = 1000 µs, 90° = 1500 µs, 180° = 2000 µs.
A korábbi 60–120° parancslimit ebből csak körülbelül 1333–1666 µs-ot használt;
a 0–180° parancs most a teljes 1000–2000 µs skálát használja. A szoftveres szög
nem bizonyít ugyanekkora fizikai elfordulást: a konkrét szervó és mechanika
végállásai továbbra is mérés alapján kalibrálandók.
A fault, TCP/WiFi-szakadás, OTA és LEDC-hibaretesz a szervókra is érvényes.

### Eseménynapló: `log`

A firmware egy kis eseménynaplót vezet arról, mi történt a `servojog`-gal: megérkezett-e a
parancs, mennyi idő telt el két parancs között, mikor kapcsolt be, állt le vagy szabadult el a
szervó, és miért. A napló célja a szaggatott mozgás, a „nem áll meg elengedésre” és a „nem indul,
majd hirtelen nagyot fordul” hibák okának kinyomozása. A napló **nem változtat a mozgáson**; a
`status` kimenete változatlan, a naplózás és a flash-írás semmit nem nyomtat magától.

```text
log              a RAM-gyűrű kiírása időrendben (a legrégebbitől az újig)
log prev         az előző indítás elmentett naplója
log clear        a gyűrű, az előző-indítás másolat és a flash-ben tárolt napló törlése
log save         azonnali mentés flash-be
```

Egy sor: `LOG  12345 ms  JOGCMD b=40 f=0 gap=103 ms q=4`. Az `ms` az indulás óta eltelt
idő (32 bites `millis()`, kb. 49 naponként fordul át). A kiírás fejléce:
`LOG header ring=256 events=<összes> lost=<felülírt> boot=<indításszám> saves=<mentések> fails=<sikertelen mentések>`,
utána egy újraindítás-előzmény sor:
`LOG resets total=<összes indulás> newest first: <ok> <ok> ...` (a legutóbbi 8 indulás oka, a
legfrissebb elöl), a vége `LOG end`. A `log prev` fejléce `LOG prev ring=192 ...`; ott a `saves` és a `fails` az
**aktuális** indítás mentéseinek száma. A `log clear` és a `log save` egy sort ír:
`LOG save: ok|unchanged|FAILED|refused (output active)`.

**Kiírás üteme.** A kiírás soronként halad a főciklusban, és csak akkor ír új sort, ha a
konzolpuffer teljesen kiürült (USB/TCP: legalább 3 ms, BLE-ről kért kiírás: legalább 8 ms
sorok között). Így a konzol 4096 bájtos puffere és a lassú BLE-értesítés nem csordul túl,
és nem vész el sor. Kiírás közben a szervóvezérlés és a biztonsági ellenőrzés normálisan fut.
A kiírt sorok (mint minden konzolkimenet) a UDP-diagnosztikába is bekerülnek.

**Gyűrű.** 256 db 10 bájtos rekord (`u32 ms, u8 kód, u8 tag, i16 a, i16 b`), RAM-ban
(`SERVO_LOG_RING_EVENTS`). A legrégebbi felülíródik; a fejléc `lost` mezője számolja. A `JOGCMD` **ritkítva** kerül
a naplóba (lásd lent), így folyamatos `servojog` mellett átlagosan 1–3 esemény/s keletkezik,
és a 192 elmentett rekord több perces munkamenetet fed le.

**Flash-mentés** (Preferences, névtér `skidilog`, kulcs `log`): a legfrissebb **192** rekord
egyetlen `putBytes` blobként (1936 bájt), 16 bájtos fejléccel (azonosító, verzió, darabszám,
indításszám, összes esemény, FNV-1a ellenőrzőösszeg). A 192 szándékos: az NVS-partíció 20 KB
(5 lap, ebből 4 használható), és a régi + új blob együtt még elfér egyetlen 4 KB-os lapon;
a 256 rekord (2,6 KB) mentésenként egy teljesen szabad lapot kívánna, és a BLE-kötések meg
a PHY-kalibráció mellett ez nem biztonságos. **Hardveren nem mértem**; ha a `fails=` nő, csökkentsd a
`SERVO_LOG_PERSIST_EVENTS` értékét. Sikertelen írás nem bontja meg a korábbi blobot. Írás **csak akkor** történik, ha egyszerre igaz: se DC-motor, se szervó nem aktív
(és nincs OTA), az utolsó esemény óta legalább 2000 ms telt el, a napló módosult a legutóbbi
mentés óta, és az előző mentés óta legalább 10 s eltelt (ez utóbbi korlátozza a flash-kopást és a
sikertelen mentések ismétlését). Aktív kimenet mellett soha nem ír, a `log save` és a `log clear`
ilyenkor `refused (output active)` választ ad. Változatlan blobot nem ír újra
(`LOG save: unchanged`). Indításkor a firmware az előző blobot egy külön „előző indítás”
pufferbe tölti (ellenőrzi az azonosítót, a verziót, a hosszt és az ellenőrzőösszeget; hibás vagy
ismeretlen tartalmat figyelmen kívül hagy), és `PWR` meg `BOOT` eseményt naplóz. **Védelem:** ha
egy előző blob betöltődött, az új indítás addig nem ír automatikusan flash-be, amíg nem történt benne
valódi munka (`servojog`, szervó-bekapcsolás); így az USB-re dugás, vagy a soros monitor
indította újraindítások nem írják felül az előző munkamenetet. A `log save` ezt szándékosan
felülbírálja, a `log clear` feloldja. Az indításszám a blob fejlécében él: csak
azokat az indításokat számolja, amelyeknek a naplója mentésre került, és a `log clear` után
1-ről indul. **Újraindítás-előzmény** (kulcs `rst`, 12 bájt): ezt minden indulás azonnal frissíti,
akkor is, ha a munkamenetben semmi nem mozdult, ezért a panelon észrevétlenül történt
újraindulások is látszanak (darabszám + az utolsó 8 `esp_reset_reason`). A `log clear` nem törli.

**Eseménykódok** (a kiírásban látható szöveg, és a rekord mezői):

| Kód | Kiírás | Mezők |
|---|---|---|
| 1 | `BOOT boot=N prev=K` | tag = `esp_reset_reason`, a = indításszám, b = az előző blobból betöltött rekordok |
| 2 | `JOGCMD b=B f=F gap=G ms q=Q` | **ritkítva**: csak az első parancs, bármelyik tengelyen ≥ 5 százalékpontos változás az utoljára naplózotthoz képest, a feldolgozott parancsok közti > 150 ms, vagy az első `0 0` parancs (a további `0 0` keepalive nem); a = kanál%·256 + villa% (alsó bájt), b = a két feldolgozott `servojog` közti idő (ms, 65535-nél telít; az indulás utáni első 65535), tag = a parancs sorban-állási ideje ms-ban (BLE, 254-nél telít), 255 = nem BLE |
| 3 | `JOGREJ why=W b=B f=F` | elutasított `servojog`; tag = ok (lent), a/b = a kért kanál/villa % |
| 4 | `ENGAGE bucket\|fork est=D.D` | a szervó bekapcsolt; a = becsült szög ×10 |
| 5 | `RELEASE <szervó> <ok> est=D.D` | a jog-szervó elengedése; tag = szervó + ok·2 |
| 6 | `DUTY <szervó> writes=N maxstep=M` | az elengedéskor: a = a jog alatti LEDC-duty írások száma, b = a legnagyobb duty-ugrás |
| 7 | `DEADMAN <szervó> held=P% since=S ms` | a sebességtartás lejárt (500 ms parancs nélkül); a = a tartott %, b = idő az utolsó parancs óta |
| 8 | `LIMIT <szervó> min\|max est=D.D` | végállás elérése (csak a belépéskor, nem minden ciklusban) |
| 9 | `RATE0 <szervó> est=D.D since=S ms` | a lassuló sebesség nullára ért |
| 10 | `LINK auth=A itvl=I us sup=S ms` | BLE-kapcsolat vagy -paraméter változása; tag = kapcsolt + hitelesített·2, a = kapcsolati intervallum (1,25 ms egység), b = felügyeleti időkorlát (10 ms egység) |
| 11 | `LINK down reason=R` | BLE lekapcsolódás, a = a lekapcsolódás oka |
| 12 | `STOPALL <usb\|tcp\|ble> active=F` | `stop all`; tag = forrás, a = jelzők (1 = szervó aktív, 2 = DC-motor aktív) |
| 13 | `LOOPGAP N ms` | a főciklus két körének távolsága 25 ms fölött, **csak aktív kimenet mellett** |
| 14 | `BLEDROP in=I refused=R late=L` | az előző BLE-`servojog` óta: I elfogadott parancs, R visszautasított (foglalt egyhelyes bejövő sor vagy függő STOP), L eldobott (200 ms-nál régebbi, vagy nem hitelesített) |
| 15 | `CMDDROP` | a parancs a feldolgozás előtt elavult munkamenethez tartozott |
| 16 | `JOGSUM N cmds gap min=A max=B ms` | másodpercenkénti összegzés aktív `servojog` mellett (a nem naplózott parancsokat is számolja): a = parancsok száma, tag = legkisebb, b = legnagyobb köz (ms); az elengedés előtt is kiírja a félkész ablakot |
| 17 | `PWR <ok>` | indításkor, a tápellátás/újraindítás oka: `poweron`, `usb`, `sw`, `panic`, `BROWNOUT` (tápprobléma!), `int_wdt`, `task_wdt`, … |

`JOGREJ` okok: 1 hibás darabszám, 2 hibás érték, 3 monitor mód átmenet, 4 WiFi-szakadás,
5 LEDC-hiba, 6 OTA, 7 DRV8833 fault, 8 DC-motor aktív, 9 szervó mással foglalt, 10 a jog
indítása sikertelen. `RELEASE` okok: `idle` (550 ms parancs nélkül), `stopall`, `link` (BLE
lekapcsolódás), `servooff` (`servo ... off`), `monitor` (monitor mód), `fault` (fault vagy LEDC-hiba),
`motor` (DC-motor átvette), `other` (pl. WiFi-szakadás).

**Panel/akku mellett (USB nélkül) használva:** végezd a mozgatást, hagyd nyugalomban legalább 2–3 s-ig
(ekkor menti a napló a flash-be; mozgás közben **nem ír**, így az utolsó, nyugalom előtti események
villanyvesztésnél elveszhetnek), kapcsold le a táplálást, majd USB-n indítsd újra, és olvasd ki:
`log prev`. Ha a `PWR` sor `BROWNOUT`, a tápellátás volt a baj.

**Gyors olvasat.** Szaggatás: a `JOGSUM` sorokban `max` jóval 100 ms fölött, a `JOGCMD` sorokban `gap` jóval 100 ms fölött, vagy `q` nagy (a
parancs sokat várt), vagy `BLEDROP` `refused`/`late` nem nulla, `LOOPGAP` sorok. „Nem áll meg”:
nincs `DEADMAN`/`RATE0`/`RELEASE` a parancsok megszűnése után, vagy a `RELEASE` `link`/`stopall`
helyett `idle`. „Nem indul, aztán nagyot fordul”: `JOGREJ`, `BLEDROP` vagy nagy `gap` a nyomás
elején, majd egy nagy `DUTY maxstep`.

### Szervó-hibaesetek (nyitott, 2026-12-07)

Panelon, a kétcsúszkás `servojog`-vezérléssel tapasztalt hibák és amit a napló mutatott.

| # | Tünet | Mit mutatott a napló / próba | Következtetés |
|---|---|---|---|
| 1 | Szaggatott mozgás; néha nem indul, aztán hirtelen nagyot fordul | 1. panelnapló: a parancsok 90–135 ms-onként érkeznek, nincs `BLEDROP`, `JOGREJ`, `CMDDROP`, `LOOPGAP`; elengedés után a becslés ≤ 125 ms-on belül megáll | A BLE-átvitel és a firmware-időzítés rendben van; a hiba a szervó fizikai viselkedésében vagy a jelében keresendő |
| 2 | A villa elengedés után sem áll meg, zúg/mozog, terhelés nélkül is kb. 1 A-t vesz fel; többször `stop all` kellett | 2. panelnapló (16 lépéses duty után): villa kalibrált határa 28..88°, `LIMIT fork min est=28.0` ismétlődik, közben a kérés `f=-50`; a firmware ilyenkor **állandó** impulzust ad; `DUTY maxstep=16`; sok `STOPALL ble` | Állandó jel mellett mozgó/áramot húzó szervó: vagy folyamatos forgású (360°-os) szervó, vagy a pozíciós szervó a mechanikának feszül, vagy hibás a visszacsatoló potméter |
| 3 | A kanál nagyon lassan és darabosan mozog | 2. panelnapló: `LIMIT bucket max est=140.0`; a fizikai út kb. a becsült szög fele | Nyitott; az app jelenlegi sebességkorlátja 30°/s (`JOG_CAP_PERCENT=50`) |
| 4 | Külső labortáp a DC-DC kimenetére (6 V, az ESP is a labortápról kapott tápot): a szervók „maguktól” jártak, nem álltak meg | A naplóban nincs nyoma (akkor még csak a mozgásos munkamenet mentődött; azóta van `LOG resets`) | A szervójel a GPIO20 (U0RXD) és GPIO21 (U0TXD) lábon van. Amíg a program nem fogja őket (ESP táp nélkül, indulás, újraindulás), lebegnek vagy HIGH-ok, és indításkor a ROM-bootloader szövege is kimegy a TX-en. A szervó ezt zajként/hosszú impulzusként értelmezi |

**Megtett lépés (2026-12-07):** a szervójelek átkerültek a GPIO1 (kanál) és GPIO0 (villa) lábra, a
DRV8833 hibabemenete a GPIO20-ra; így indításkor nem érik őket UART-jelek. Ezután próba panelon: `servo fork 90` (1500 µs) — ha a villa
erre is folyamatosan forog, a szervó 360°-os vagy hibás. Minden próba után `log prev`, és a `LOG resets`
sorból látszik, volt-e közben újraindulás (`BROWNOUT`, `panic`, `*_wdt`).

**Eredmények (2026-12-07, a fenti hibák lezárása).**
- **Újraindulás nem volt:** a `LOG resets` sorban csak `poweron` (és a feltöltéskori `usb`); a
  „maguktól járó” szervók nem újraindulási hurokból jöttek.
- **A jel hibátlan:** `servomeasure` (lent) a lábon 50 Hz-et, 20000 µs periódust és a kért
  szélességet mérte (pl. 1333 µs, ±1 µs), fix pozícióban és `servojog` közben is.
- **Darabosság oka:** a 16 számlálós minimális lépés (≈3,5°) → 2-re visszavéve.
- **„Nem áll meg” oka:** a 3000 ms-os helyzettartás alatt a szervó zúgva tartott; a napló szerint
  ilyenkor 0,7–1 s után jött a STOP, a firmware magától 3 s-nál engedett volna → 550 ms.
- **Lassúság oka:** az app a 60°/s-os maximum felét engedte (`JOG_CAP_PERCENT = 50`) → 100.
- **Áram:** panelon mérve az összáram 43 mA alap, legfeljebb 51–52 mA mozgatás közben.

### Diagnosztika: `servomeasure`

```text
servo fork 60
servomeasure fork
```

Aktív szervójelnél 120 ms-ig mintavételezi a láb szintjét (blokkoló, csak USB-s diagnosztikára),
és kiírja: `MEASURE fork GPIO0 pulses=6 width_us min=1333 mean=1333 max=1333 period_us min=20000
max=20000 ledc_freq=50 expected_us=1333`. A szervó tényleges szögét nem méri, csak azt, amit a
láb kiad. Kikapcsolt jelnél elutasítja.

**Korlátok.** A `diagnostics.hpp` UDP-számlálói (rejected/overwritten/replay_lost/send_drops)
nem kerülnek a naplóba. A BLE-sor elavulási küszöbe (`Inbox::MaxAgeMs` = 200 ms) a `q` és a
`BLEDROP late` mezőből látható, de a napló nem módosítja. Az 5 ms-nál sűrűbb BLE-paraméterváltás
összevonódhat. Az `enqueued`-ből számolt `in` a BLE-parancsokat számolja, nem csak a `servojog`-ot.

## Telefonos BLE

Az `esp32-c3-supermini-ble` az alapértelmezett PlatformIO-környezet. A telefon a
`Mini Skidi V3.1` BLE-eszközhöz csatlakozik. Induláskor a BLE és az USB-konzol
elérhető, a WiFi rádió ki van kapcsolva.

1. Az első párosításhoz emeld fel a lánctalpakat, válaszd le a boost 5 V kimenetét
   az ESP32 5V/VIN lábáról, és az ESP32-t USB-ről tápláld. A firmware rögzített
   párosítási kódja `123456`. Az USB-soros konzolban a `ble passkey` paranccsal is ellenőrizhető.
2. Androidon vagy iPhone-on BLE GATT klienssel (például nRF Connect for Mobile)
   keresd meg a robotot, csatlakozz, majd add meg a kódot a telefon párosítási kérésére.
   A hitelesített kapcsolat adatai elmentődnek, így ugyanaz a telefon újracsatlakozáskor
   ismét használhatja őket.
3. Iratkozz fel a TX értesítésekre, majd az RX-be írj szöveget a kliens
   **Write Request / Write with response** módjával. Egy írás egy teljes parancs.
   A záró CR/LF elhagyható. A 20 bájtnál hosszabb parancsokhoz 23 bájtnál nagyobb
   ATT MTU szükséges, például 64. Első parancsnak küldd a `status` szót.

| GATT mező | UUID |
|---|---|
| Nordic UART Service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| RX, írás | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
| TX, értesítés | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

Egyszerre egy BLE-kliens használhatja a konzolt. A telefon a GATT-írásra
átvételi visszajelzést kap. A parancs végrehajtásának eredményét a TX szövege jelzi,
amely a kimenetek lekapcsolása után érkezhet meg. Egy feldolgozásra váró parancs fér
a sorba. A `stop all` törli a várakozó parancsot és elsőbbséggel állít le.
A 200 ms-nál régebben beérkezett várakozó parancs kiesik.

A BLE-s motor- és szervóimpulzus legfeljebb **500 ms**. Az 500 ms-nál hosszabb
explicit motoridőt a firmware elutasítja. A szervójel 500 ms után leválik. A `servojog`
sebesség-holtembere (500 ms) ugyanezt a korlátot használja, ezért folyamatos mozgáshoz a
klienstől ismételt `servojog` frissítés kell; a mozgás nélküli helyzettartás
(`SERVO_JOG_IDLE_RELEASE_MS`, 3 s) a BLE-s `stop all` és a kapcsolatvesztés hatására
azonnal megszűnik.
A `level` statikus mérőpróba USB-ről vagy az aktív monitor mód TCP-konzoljáról érhető el. A
mozgás egyenként indított, véges impulzusokból áll. A meglévő 1 s pihenőidő továbbra is
érvényes.

A robot az első hitelesítés után **30–45 ms** kapcsolati intervallumot, nulla periféria-késleltetést
és **6 s** linkfelügyeleti időt kér. A tárgyalt értékek az USB-s vagy BLE-s `status`
válasz `interval_us` és `supervision_ms` mezőiben láthatók. Ha a telefon mást használ,
a motor- és szervóimpulzus 500 ms-os korlátja akkor is érvényes. Kapcsolatvesztéskor a
firmware leállítja a BLE-vel indított mozgást, törli a várakozó parancsot,
és újra hirdeti a szolgáltatást. Újracsatlakozás után új parancs kell a mozgáshoz.

Ha egy telefon csatlakozik, de **45 s** alatt sem hitelesít (a webalkalmazás 30 s-os
hitelesítési ablakánál hosszabb, így az első Android-párosítás közben begépelt `123456`
kód nem szakad meg), a firmware bontja a kapcsolatot, és újra hirdet. A hitelesített
kapcsolatot ez az időzítő sosem bontja; az időzítő kapcsolatonként újraindul.

A `status` első sora változatlan; a második sor, a `BLEDIAG`, hibakeresési egész számokat
ad. `sec_rc` a `ble_gap_security_initiate` visszatérési értéke, `enc` az utolsó
`ENC_CHANGE` állapota, `flags` a biztonsági jelzők bitmaszkja (1 titkosított, 2 hitelesített,
4 párosított), `pk` az utolsó `PASSKEY_ACTION` művelete, `repeat` az indulás óta kezelt
ismételt párosítási kérések száma (a robot ilyenkor törli a régi párosítást), `disc` az
utolsó bontás oka. A `-1` azt jelenti, hogy az adott kapcsolaton még nem történt ilyen
esemény; a `repeat` és a `disc` kapcsolatok között is megmarad, a többi új kapcsolatnál törlődik.

Ismert viselkedés (macOS-kliens, `bleak`-kel mérve): gyors bontás és újracsatlakozás után a Mac
néha nem kezdi el a titkosítást. A robot ilyenkor `BLE=pairing` állapotban marad, majd a
párosítási eljárás 30 s-os időtúllépése (`enc=13`, `disc=534`) után maga bontja a kapcsolatot,
és újra hirdet. A Security Request ismétlése nem segített. Androidos telefonnal ezt külön ellenőrizni kell.

### Helyszíni ellenőrzés

- A párosítás után akkus üzemhez húzd ki az USB-t, majd kösd vissza a boostot.
  Emelt lánctalppal, a telefon WiFi-jét kikapcsolva kérj `status` választ. Küldj
  `motor left forward` parancsot, majd külön próbáld ki a `stop all` leállítást
  a pulzus alatt.
- A kialkudott linkfelügyeleti időn belül próbálj rövid ideig árnyékolni vagy az
  üzemi hatótáv szélére lépni, majd térj vissza. A mozgás határideje marad 500 ms.
  Ellenőrizd, hogy lehet-e új `status`-t kérni ugyanazon a kapcsolaton. A Bluetooth
  kézi kikapcsolása ehhez a próbához azonnali bontást válthat ki.
- A következő próbán hagyd a telefont a rádiós hatótávon kívül a kialkudott
  felügyeleti időn túl. Visszatéréskor csatlakozz újra, kérj `status`-t, és figyeld,
  hogy a robot csak új motorparancs után indul-e.
- A teljes fogyasztást a boost 5 V kimenetén mérd azonos akkuállapotnál. Hasonlítsd
  össze a kikapcsolt és bekapcsolt monitor mód átlag- és csúcsáramát álló motorokkal,
  majd azonos motorimpulzusokkal. A build és a hostteszt a rádiós stabilitást és az
  áramfelvételt nem méri.

## Monitor mód

A BLE-konzolon vagy az USB-soros konzolon küldd a `monitor on` parancsot.
A robot a beállított WiFi-hálózatra kapcsolódik, és elindítja a jelszavas OTA-t,
a nyers TCP-konzolt (23-as port) és az UDP-hibamonitort (3233-as port). A BLE
és az USB-konzol továbbra is használható. A `status` mutatja a kapcsolódás
állapotát és az IP-címet. A számítógépről a TCP-konzolhoz használható az
`nc mini-skidi-v31.local 23`, a külön naplózáshoz pedig a [hibamonitor](#vezeték-nélküli-hibamonitor).

A `monitor off` parancs lezárja a hálózati szolgáltatásokat, és kikapcsolja
a WiFi-t. Az átváltás megvárja a motorok és a szervójelek leállását; addig új
mozgás nem indítható. OTA alatt nem lehet módot váltani. Az észlelt WiFi- vagy
TCP-szakadás a monitor módban is leállítja a mozgást. A mód a BLE-kapcsolat
bontása után is aktív marad. Minden újraindítás után kikapcsolt állapotból indul.

Az aktív monitor mód és egy már futó, hálózaton elérhető WiFi-s firmware is
fogadhatja a BLE-firmware-t az eredeti OTA-partícióra. A számítógép legyen
ugyanazon a hálózaton, és állítsd be a futó firmware-hez tartozó OTA-jelszót.

```sh
~/.platformio/penv/bin/pio run -e esp32-c3-supermini-ble-ota -t upload
```

Ha a telefon még nincs párosítva, add meg a `123456` párosítási kódot. A kódot
az USB-soros konzolon a `ble passkey` paranccsal is ellenőrizheted. Párosított telefonról
újra bekapcsolható a monitor mód a következő OTA-frissítéshez.

## WiFi és OTA

Ugyanezeket a szolgáltatásokat a monitor mód kapcsolja be az alapértelmezett
BLE-firmware-ben. Az `esp32-c3-supermini-smoke` és `esp32-c3-supermini-ota`
környezetek WiFi-s firmware-e automatikusan indítja őket.

A robot akkumulátorról is kizárólag az `include/secrets.hpp`-ben megadott helyi
hálózatra csatlakozik (minta: `include/secrets.example.hpp`; a fájl nincs verziókezelve). Nincs saját hozzáférési pont
vagy külön háttérkeresés. Ha a kapcsolat nem jön létre vagy megszakad, 30 másodperces
időközzel újrapróbálkozik; az USB-konzol közben használható. A TCP és OTA a kapcsolat
helyreállásakor újraindul. A WiFi-műveletek megvárják a motorok PWM-leválasztását;
álló motorok mellett a loop röviden átadja a CPU-t az ütemezőnek.

A maximális WiFi-adóteljesítmény 8,5 dBm; ezzel ezen a panelen a csatlakozás
ellenőrizve. Az `include/smoke_config.hpp` `WIFI_TX_POWER_QUARTER_DBM` értéke
(negyed-dBm egységben: 34) mérés alapján kalibrálható, ha a kapcsolat vagy a
szükséges hatótáv indokolja.

```sh
nc mini-skidi-v31.local 23
```

A konzol induláskor a WiFi API visszatérési státuszát, csatlakozáskor az IP-címet,
új hibakódnál annak számát és nevét írja ki; nincs ismétlődő hálózati naplóáradat.
A `36 (STA_LEAVING)` önmagában nem bizonyít hibás jelszót.

Egyszerre egy távoli kliens fogadható. Az észlelt TCP-szakadás minden motort leállít;
észrevétlen hálózati kimaradáskor a véges impulzus akkor is lejár. A naplózás
korlátozott pufferből, rövid, nem blokkoló írásokkal történik. Nem olvasó vagy
hiányzó kliensnél naplósorok elveszhetnek; az egyik kapcsolat nem tarthatja fel a másikat.
A `status` a kiadott PWM duty-t és az aktuális vagy utolsó impulzus
regiszterdiagnosztikáját mutatja; motorfordulatot vagy fizikai kimeneti jelet nem mér.

```sh
~/.platformio/penv/bin/pio run -e esp32-c3-supermini-ota -t upload
```

OTA hostname: `mini-skidi-v31.local`. A jelszót a firmware az `include/secrets.hpp`
`MINI_SKIDI_OTA_PASSWORD` értékéből, a feltöltés a `secrets.ini`-ből veszi (minta:
`secrets.ini.example`), a kettőnek egyeznie kell. A fenti parancs az automatikusan
induló WiFi-s firmware-t telepíti. Az OTA-t még nem futtató vezérlőre USB-n lehet
feltölteni a firmware-t. A firmware az OTA kezelését már a hitelesítés és flash-előkészítés előtt
elhalasztja, amíg minden motor PWM-kimenetét sikeresen leválasztotta. OTA közben
motorparancs tiltott; OTA-hiba után sincs automatikus mozgás.

## Vezeték nélküli hibamonitor

A monitor mód bekapcsolása után a `monitor.py` külön UDP-csatornán figyeli
az ESP-t. Nem foglalja el a TCP-konzolt, nem indít motort vagy szervót, és nem tölt
fel firmware-t. Python 3 standard library szükséges, külön csomag nem kell.

```sh
python3 monitor.py --host mini-skidi-v31.local --log /tmp/mini-skidi-debug.log
```

Ha a névfeloldás nem működik, `--host <az ESP IP-címe>` használható.
Több hálózati interfésznél a `--bind <a gép helyi WiFi IPv4-címe>` választja ki a
forráscímet. A `--duration 30` harminc másodperc után kilép; egyébként Ctrl-C állítja
le. A meglévő naplóhoz **hozzáfűz**, nem írja felül; a szülőkönyvtárnak léteznie kell.
Minden bejegyzést rögtön fájlba és terminálra ír (ez nem garantál fizikai lemezre
szinkronizálást egy gépleállás előtt). A monitor csak az aktuálisan feloldott ESP-cím
UDP 3233-as portjáról fogad protokollhelyes, legfeljebb 512 bájtos eseményeket.

A monitor bekapcsolja a megfigyelést: `SKIDI_DIAG WATCH` azonnal a cím feloldásakor,
majd 10 másodpercenként; `SKIDI_DIAG KEEP` 5 másodpercenként. Egyetlen megfigyelő van.
Kilépéskor `SKIDI_DIAG STOP` kérést küld. Ha ez elveszik vagy a számítógép leáll,
30 másodpercnyi megújítás nélküli idő után lejár az ESP megfigyelési munkamenete,
és megszűnik a periodikus diagnosztikai küldés. A korlátozott helyi eseménytörténet
megmarad; nincs saját WiFi-hozzáférési pont és nincs folyamatos műsorszórás.

A fájl sorai: **gazdagép UTC időbélyeg, HOST vagy DEVICE, JSON-kódolt szöveg**.
A DEVICE szöveg a teljes eredeti eseménysor visszaállítható reprezentációja; a
vezérlőkarakterek escape formában maradnak, ezért nem vezérelhetik a terminált.
A fájl nem önálló JSON/JSONL formátum. Az ESP eseményeinek fejléce:

```text
SKIDI_DIAG boot=1234abcd seq=42 ms=12345 HEARTBEAT ...
```

- `boot`: az adott indulás azonosítója; megváltozása újraindulást jelez.
- `seq`: az esemény 32 bites sorszáma, az előzmények visszajátszásakor változatlan.
- `ms`: az ESP indulástól számított 32 bites milliszekunduma, nem UTC idő.
- `BOOT`, `WIFI`, `HEARTBEAT`, `COUNTERS`, `OTA`: indulási, kapcsolati, állapot-, számláló- és OTA-események;
  a konzolüzenetek is megjelennek a diagnosztikai események között.

Az állapotmezők értelmezése:

| Esemény / mező | Mit mutat? |
|---|---|
| `BOOT reset`, `build`, `core` | Az ESP által jelentett reset oka számmal/névvel, a fordítás és Arduino core azonosítása. |
| `BOOT rtc_valid`, `prev_*` | Érvényes-e az előző OTA RTC-összegzése; előző indulás, OTA-szakasz, bájtok, teljes méret, eltelt idő, hiba. Érvénytelen RTC esetén a nullák nem bizonyítanak hibamentes előzményt. |
| `WIFI_EVENT event_ms`, `reason`, `disconnects`, `status`, `rssi` | Az eredeti WiFi-callback ideje indulástól számított ms-ban (a fejléc `ms` mezője a későbbi naplózás ideje), az esemény oka és kódja, szakadásszámláló, naplózáskori API-státusz és RSSI dBm-ben. Levált állapotban az RSSI nem megbízható kapcsolati mérés. |
| `HEARTBEAT heap`, `min_heap`, `largest` | Szabad heap, indulás óta mért minimum és legnagyobb szabad 8 bites memóriablokk, bájtban. |
| `loop_gap_ms`, `loop_gap_max_ms` | Az utolsó loop-jelentkezés óta eltelt idő és az észlelt maximum; OTA alatti hosszú érték lehet a core blokkoló feltöltésének következménye. |
| `ota_stage`, `prev_ota_stage` | 0: nyugalmi, 1: indult, 2: adatátvitel, 3: befejeződött, 4: hiba. |
| `OTA_PROGRESS bytes`, `total`, `elapsed_ms`, `rate_Bps` | Fogadott bájtok, várt összméret, OTA kezdete óta eltelt idő és átlagos bájt/másodperc. |
| `stall_ms`, `ota_stall_ms`, `callback_gap_max_ms` | Utolsó bájtváltozás óta eltelt idő, illetve a progressz-callbackek közt észlelt leghosszabb idő. Callback nélkül az OTA-mérőszámok frissítése is szünetelhet. |
| `OTA_ERROR`, `OTA_END`, `phase` | A core hibája kóddal/névvel vagy befejezés. `phase=prestart`: AUTH/BEGIN hiba az `onStart` előtt; a nulla bájt/időtartam ekkor nem mért adat, nem az előző feltöltés eredménye. `phase=transfer`: a firmware által már megfigyelt feltöltés. A CONNECT/RECEIVE hibát követő másodlagos END hiba ugyanennek az átvitelnek a bájt- és időadatait őrzi meg. |
| `COUNTERS overwrite`, `send_drops`, `last_send_errno`, `wifi_queue_drops`, `replay_lost`, `text_truncated`, `rx_errors`, `socket_errors` | RAM-történet felülírásai, sikertelen helyi UDP-küldési próbák és a legutóbbi ilyen hiba errno-kódja, WiFi eseménysor túlcsordulása, visszajátszásból kiesett események, csonkított eseményszövegek, váratlan UDP-vételi és socket-nyitási hibák. A sikeres helyi küldés nem igazolja a hálózati kézbesítést. |
| `COUNTERS console_drop_bytes`, `serial_drop_bytes`, `tcp_drop_bytes` | Külön számlálók: konzolpuffer/formázás során elveszett bájtok, illetve az USB-soros és TCP-kimenetre át nem adott bájtok. Ezek nem azonosak a diagnosztikai UDP-csomagvesztéssel. |
| `rejected` | A firmware által elutasított diagnosztikai UDP-kérések száma; a HOST elutasítási összegzés ettől külön, a monitorhoz beérkező csomagokra vonatkozik. |

A HOST sorok mutatják a feloldott cím változását, a névfeloldás hibáját/helyreállását,
az öt másodpercig hiányzó érvényes csomagokat és a vétel helyreállását. A címfeloldást
10 másodpercenként ismétli; hiba esetén megtartja az előző IP-t. A késlekedő rendszeres
névfeloldás nem blokkolja a csomagkezelést vagy a kilépést. A sorszámugrás **hiányt vagy
sorrendcserét** jelez, nem bizonyít resetet; a később beérkező hiányzó csomagot külön
jelzi. A visszajátszás duplikátumait indulásonként 2048 sorszámnyi ablakban szűri,
legfeljebb nyolc indulás adatait tartja. Ezen belül egy régi indulás késői csomagját
nem jelenti újabb resetként. A 32 bites sorszámátfordulást kezeli; legalább 2³¹
kihagyott esemény után új monitorindítás szükséges az egyértelmű sorrendhez.

OTA vizsgálathoz hagyd futni a monitort, és másik terminálból indítsd a feltöltést.

```sh
~/.platformio/penv/bin/pio run -e esp32-c3-supermini-ble-ota -t upload
```

Őrizd meg a feltöltő normál kimenetét is a monitor naplója mellett. A feltöltő
részletes `-d` opciója jelszót is kiírhat, ezért a szokásos OTA-kimenetet használd.
Az OTA kezdet/progressz/hiba/vég eseményei a feltöltési callbackekből is küldhetők,
amikor a fő loop az OTA műveletben van; a hitelesítés és a core `onStart` előtti
műveletei nem rendelkeznek ugyanilyen firmware-callback láthatósággal.

**A WiFi-kimaradás alatt szünetel az UDP-hibamonitor.** A legutóbbi
64 RAM-eseményt új megfigyelési munkamenetkor visszajátssza, amíg azokat újabbak nem
írják felül. A BOOT esemény külön pillanatképe ezen kívül megmarad az adott induláson
belül, és friss WATCH esetén akkor is elküldi, ha már kiesett a gyűrűpufferből.
Átmeneti helyi UDP-küldési hibánál a küldendő esemény és eredeti sorszáma megmarad,
és legalább 10 ms után újrapróbálkozik. Ez a BOOT- és sürgős OTA-eseményekre is igaz;
az új OTA-vég/hiba esemény a korábbi történet előtt kap küldési lehetőséget. Hosszabb
elakadás közben az új események továbbra is felülírhatják a 64 elemű történetet; ezt
a `replay_lost` számlálja. A `send_drops` sikertelen próbákat számol, nem bizonyított
végleges eseményvesztést. A normál KEEP/WATCH megújítás nem ismétli a teljes történetet. A kis, ellenőrzőösszeggel
védett `RTC_NOINIT` összegzés a korábbi OTA állapotát a támogatott újraindulásokon át
őrizheti, de teljes áramtalanítás és egyes resetfajták ezt elveszíthetik. UDP-n a kézbesítés nem garantált;
a naplóhiányból önmagában nem dönthető el, hogy rádiós szakadás, táp/reset,
firmware-elakadás vagy csomagvesztés történt. A monitor az ok elkülönítéséhez ad
időrendi bizonyítékot, a korábbi OTA-megszakadások oka még nincs igazolva.

A monitor tesztjei kizárólag helyi loopback UDP-t használnak: protokollvalidáció,
forrásellenőrzés, sorrendcsere, visszajátszás, sorszámátfordulás, resetazonosítás,
kimaradás/helyreállás, megújítás/leállítás, naplóhozzáfűzés és terminálvédett szöveg.

## DC-driver diagnosztika: parancs, PWM és fizikai kimenet

A motorparancs visszaigazolása a parancs elfogadását jelenti. A LEDC-regiszterek
visszaolvasása azt ellenőrzi, milyen duty/frekvencia van az ESP PWM-perifériájában;
ez nem feszültségmérés a driver bemenetén vagy a motor kapcsain, és nem fordulatszám-
vagy árammérés. A firmware-ben nincs motortáp-, áram- vagy forgásérzékelő.

A `MOTOR_DIAG` sorok a normál konzolon és a vezeték nélküli monitor `LOG`
eseményeiben látszanak; a `status` az aktív vagy az utolsó impulzusról ad adatot.

| Mező / szakasz | Értelmezés |
|---|---|
| `stage=start`, `stage=target`; `mode`, `pin`, `cmd`, `reg`, `expected`, `freq`, `expected_freq`, `pad`, `idle_pad`, `sample_ms` | Vezérlési mód (`pwm`/`level`), aktív GPIO, kért duty, visszaolvasott és várt regiszterérték/frekvencia, a két iránylábon mért pad-szint, mintavételi idő. A célérték mintája legalább 1 ms-mal annak kiadása után, a leállási határidő előtt készül; a firmware nem várakozik miatta. |
| `stage=status` | Futás közbeni aktuális regiszter- és pad-minta. A 100%-os `cmd=255` helyes FULL ON visszaolvasása `reg=256`; nulla duty mellett a `freq=0` normális. `level` módban `reg=0` és `freq=0` a helyes érték, mert nincs LEDC a képben. |
| `stage=stop`, `stage=last_pulse`; `dir`, `elapsed_ms`, `cmd`, `target`, `target_sampled`, `sample`, `reg`, `freq`, `pad`, `idle_pad`, `sample_ms`, `zero`, `detach` | Az utolsó futás összegzése, a futás közben eltárolt `start` vagy `target` mintával. A `target_sampled=1` a minta meglétét jelenti, nem sikeres fizikai meghajtást. A `zero`/`detach` a leállítási API-műveletek eredménye; a sor kiírása ezek után történik, a regiszterminta nem leállítás utáni mérés. |
| `FAULT GPIO20 level`, `event`, `observed`, `at_ms`, `stop` | Mintavett LOW/HIGH szint; `INITIAL`, `ASSERTED`, `CLEARED` vagy a megszakításban észlelt, olvasáskor már HIGH `SHORT_PULSE`; megfigyelt hibaesemények száma, az utolsó ilyen esemény feldolgozási ideje és a kimenetleállítás eredménye. Az ISR-élek összeolvadhatnak: ez nem teljes fizikai élszámláló, és nincs impulzushossz-mérés. |

A DRV8833 GPIO20 hibabemenet LOW szintje hibajelzés. A HIGH / `fault=clear` kizárólag
a mintavett bemenet állapotát jelenti: nem bizonyítja a driver tápellátását,
engedélyezését vagy a motor mozgását. A felhúzott, de a driverhez ténylegesen nem
bekötött GPIO20 szintén HIGH lehet; a robotról leválasztott ESP tesztje nem
driverhardver-teszt. A TB6612-ről nincs az ESP-re kötött hibavisszajelzés;
a közös `fault=clear` nem külön TB6612-állapot.

A [projekt bekötési dokumentumának](Mini_Skidi_V3.1_projekt_doksi.md) 4.0–4.2
szakasza alapján, álló kimenetek mellett ellenőrizhető:

| Driver | Bekötés / engedélyezés |
|---|---|
| TB6612, bal és jobb hajtás | A projektben VCC: 3,3 V; VM: a boost 5 V-os sínje; STBY, PWMA és PWMB fixen 3,3 V. Az engedélyezési feltételeket a [Toshiba adatlap](https://toshiba.semicon-storage.com/info/datasheet_en_20141001.pdf?did=10660) írja le. |
| DRV8833, kar | A projektmodul VCC-je: 5 V; EEP/nSLEEP engedélyezve a zárt J1 jumperrel vagy a dokumentált 3,3 V-os bekötéssel. Az engedélyezést és az nFAULT jelzését a [TI adatlap](https://www.ti.com/lit/ds/symlink/drv8833.pdf) írja le. GPIO20 csak tényleges ULT/nFAULT-összekötés és közös GND mellett értelmezhető driverjelként. |
| Közös referencia | ESP, boost és mindkét driver GND-je közös. A logikai és motortáp meglétét a driver saját csatlakozóin ellenőrizd. |

A már használt, **kézzel indított** rövid motorpróba alatt a vezeték nélküli naplót
és a fizikai mérést együtt érdemes értelmezni. Egy 200 ms-os karimpulzust a szokásos
multiméter kijelzője nem követi; erre való a `level` statikus szintpróba (max 5000 ms).
A tápbeesés és a 20 kHz-es jel időbeli vizsgálatához megfelelő időfelbontású műszer kell. A driver bemenetén meglévő
jel, a driver két motorkimenete közötti jel és a tényleges forgás három külön
ellenőrzés. H-híd kimenetét a megfelelő differenciális mérési módszerrel vizsgáld;
a két motorkivezetés egyike sem tekinthető közös GND-nek.

A 6 V-os DC-motorok **100% duty** értéke a rendelkezésre álló, jelenleg 5 V-os tápot
használja ki; nem állít elő 6 V-ot. Ez a diagnosztika nem változtat a szervók
impulzusskáláján és nem indít automatikus mozgást.

## Motorvédelem és a próba értelmezése

A fault- és időkorlát-ellenőrzés a bemenetkezelés előtt és közben fut; egy transport
legfeljebb 32 bájtot és egy teljes parancsot dolgozhat fel körönként. A határidő
falióra-alapú: lassabb loop esetén sem tolódik ki a rámpalépések számával. A véges
impulzus szoftveres védelem; nem helyettesít független hardveres vészleállítást.

A DRV8833 aktív LOW faultja mindhárom motort leállítja, és ugyanabban a loopban
függő motorparancs sem indulhat el. LEDC API-hiba után minden új motorindítás resetig
tiltott. Sikertelen PWM-leválasztásnál megmarad az újrapróbáláshoz szükséges állapot,
nincs sikeres STOP-visszaigazolás, és a WiFi-átállás/OTA tiltva marad. A fault naplója csak a
kimenetek leállításának megkísérlése után keletkezik; a sikertelen stop hibaként látszik.

A rámpa alapból **50 ms alatt éri el a kért duty-t**, így már egy 100 ms-os karimpulzus
második fele is a kért értéken fut.

A kar időkorlátja **1000 ms alapérték / 3000 ms maximum**, a projektdokumentáció 3–4 s-os
folyamatos emelési korlátja szerint. Az N20-06-30 az 5 V-os sínen kb. 25 f/perc, ezért a
korábbi 200 ms-os alapérték a kimenő tengelyt 0,1 fordulatnál kevesebbel mozdította volna:
a kar fogaslécén ez nem látható elmozdulás. Ez önálló hiányosság volt, **nem a kar
mozdulatlanságának igazolt oka** – a mért állapot szerint a kar kimenetén egyáltalán nem
folyik áram, amire a hosszabb impulzus nem magyarázat.
Végálláskapcsoló és terheléses árammérés továbbra sincs, ezért 3000 ms stall alatt is
végigfut: a mechanikai akadályt előbb ellenőrizd, és a hosszú impulzust felemelt karral,
szabadon futó mechanikával próbáld ki először.

### `level` – statikus szintpróba méréshez

```text
level <left|right|arm> <forward|reverse|up|down> [duration_ms]
```

A `level` a kiválasztott motor **aktív iránylábát sima `digitalWrite`-tal tartja HIGH-on**,
a másikat LOW-on: nincs LEDC-csatorna, -timer és -jelirányítás a képben. Alapérték
**3000 ms**, maximum **5000 ms** – ennyi idő alatt egy kézi multiméter már beáll a driver
bemenetén, kimenetén és tápján. Ez mérési segédlet, nem üzemmód.

Ugyanazok a védelmek érvényesek rá, mint a `motor` parancsra: aktív fault, OTA, futó
szervó vagy futó motor blokkolja, a `stop <motor>` és a `stop all` azonnal megállítja,
és a leállás után ugyanaz az 1000 ms pihenő jár. 100% duty mellett a LEDC amúgy is
FULL ON (statikus HIGH), tehát a `level` elektromosan ugyanazt kéri – a különbség az,
hogy **a PWM-perifériát teljesen kihagyja**, és mérhető ideig tart.

### Pad-visszaolvasás: `pad` és `idle_pad`

A `MOTOR_DIAG` sorok minden szakaszban két új mezőt írnak ki:

| Mező | Jelentés |
|---|---|
| `pad` | Az **aktív** láb tényleges pad-szintje a `GPIO.in` regiszterből. |
| `idle_pad` | Az **inaktív** láb pad-szintje; épen működő vezérlésnél mindig `0`. |
| `mode` | `pwm` (LEDC) vagy `level` (statikus `digitalWrite`). |

Ez más, mint a `reg`/`freq`: azok csak a LEDC-periféria *beállítását* olvassák vissza,
a lábra jutó jelet nem. A firmware ezért az `ledcAttach` után újra engedélyezi a pad
bemeneti bufferét (`gpio_input_enable`, csak az IO_MUX bemeneti bit – a LEDC kimeneti
jelirányítás és az output enable érintetlen).

**100% duty mellett a LEDC FULL ON, azaz statikus HIGH, ezért `pad=1` a kötelező
érték a teljes impulzus alatt.** Ha ilyenkor `pad=0` jön, a lábat kívülről lehúzza
valami (rövidzár GND-re, vagy a pad valójában nem hajt) – ez a hiba a korábbi,
csak regiszteres diagnosztikával láthatatlan volt. 100% alatti duty-nál a `pad`
egy pillanatnyi minta egy kapcsoló jelből, ott mindkét érték jogos.

Az `idle_pad=1` egy futó impulzus alatt azt jelentené, hogy a H-híd mindkét bemenete
aktív – ez a firmware szerint nem fordulhat elő, de a mérés most kimondja.

### Ha a kar semmit nem csinál – hardveres ellenőrzési sorrend

Mért állapot: a `MOTOR_DIAG arm` sorok `cmd=255 reg=256 freq=20000` értéke a működő
bal és jobb hajtással azonos, az impulzusok a teljes `elapsed_ms`-t végigfutják,
és a kar kimenetén **egyáltalán nem folyik áram**. A firmware oldala tehát nem
különbözteti meg a kart a működő motoroktól – a szakadást a kar ágában kell keresni.

Első lépés a pad bizonyítása, mérőeszköz nélkül:

```text
motor arm up 100 500
status
```

A `pad=1 idle_pad=0` azt jelenti, hogy a GPIO4 valóban 3,3 V-ot hajt: az ESP32 és a
firmware ki van zárva, a hiba a GPIO4/GPIO3 utáni vezetéken, a DRV8833-on vagy a
motoron van. `pad=0` esetén a lábat kívülről lehúzza valami, vagy a pad nem hajt –
akkor a következő tábla 2. pontja a kezdet.

Utána indíts egy mérhető szintpróbát és mérj a sorrend szerint:

```text
level arm up 5000
```

| # | Mérés a `level arm up 5000` alatt | Elvárt | Ha nem stimmel |
|---|---|---|---|
| 1 | DRV8833 VCC – GND | ~5 V (2,7 V alatt UVLO) | A modul VCC-je nincs az 5 V-os boost sínre kötve, vagy a sín beesik. A DRV8833-nak nincs külön logikai tápja: ez az egy láb hajtja a logikát és a kimeneteket is. |
| 2 | ESP GPIO4 – GND (`up`), illetve GPIO3 – GND (`down`) | ~3,3 V | Ha a `pad=1`, de a driver bemenetén 0 V: szakadt vagy rossz sorba dugott vezeték, hidegforrasztás, vagy a modul bemenete GND-re van zárva. |
| 3 | DRV8833 EEP / nSLEEP – GND | ~3,3 V | Nyitott J1 forrasztási jumpernél a chip **alszik**: minden kimenet Hi-Z, nulla áram, és bekötetlen ULT mellett az ESP semmilyen hibát nem lát. Ez pontosan a most tapasztalt tünet. |
| 4 | OUT1+OUT3 ↔ OUT2+OUT4 **differenciálisan** | ~5 V-hoz közel | Nulla feszültség párhuzamosított csatornáknál tipikusan **felcserélt keresztkötés** (OUT1+OUT4 / OUT2+OUT3): a két félhíd egymással szemben dolgozik, ez rövidzár a hídon. A projektdoksi 4.1 szakasza ezt kifejezetten tiltja. |
| 5 | Motor a driverről leválasztva, 5 V közvetlenül a motorra | forog | Ha nem forog: a motor, a bekötése vagy a mechanika a hibás, nem a driver. |
| 6 | Motor ohmmérővel, driverről leválasztva | néhány ohm | Szakadás: törött vezeték, letört forrasztás vagy elhalt kefe. |

**Kereszt-teszt, ha a fenti mérésekből nem derül ki:** kösd rá a DRV8833
IN1+IN3 bemenetét egy második vezetékkel a **GPIO5**-re, az IN2+IN4-et a **GPIO6**-ra
(a TB6612 AIN1/AIN2 maradhat rajtuk – logikai bemenetek, nagy impedanciásak), majd:

```text
level left forward 5000
```

- Ha a **kar megmozdul**, a hiba a GPIO4/GPIO3 lábakon vagy azok vezetékén volt.
- Ha a bal lánctalp megy, de a kar nem, akkor a hiba **biztosan a DRV8833 ágban** van:
  táp, EEP, kimeneti keresztkötés vagy a motor. A GPIO4/GPIO3 és a firmware kizárva.

A `fault=clear` / `FAULT GPIO20 level=HIGH` továbbra **nem bizonyíték**: a naplóban
egyetlen fault esemény sincs (`observed=0`), de a GPIO20 a belső felhúzástól is HIGH,
ha az ULT láb nincs bekötve. A 4. pont rövidzárja épp túláramot és `nFAULT` LOW-t
okozna – bekötött ULT nélkül ez láthatatlan marad. A hibakeresés idejére érdemes az
ULT lábat tényleg a GPIO20-ra kötni, közös GND-vel.

Első fizikai próba:

1. Emeld fel a lánctalpakat; USB-programozáskor válaszd le a boost 5 V-ot az ESP32
   5V/VIN lábáról a projekt meglévő tápellátási szabálya szerint.
2. Először `status`; a számok nélküli hajtásparancs 100% / 500 ms, a karparancs
   100% / 1000 ms. Kisebb teljesítményhez adj explicit duty-t és időt, például
   `motor left forward 20 500`.
3. Minden leállás után várj legalább 1 másodpercet. Ellenőrizd a tényleges irányt,
   tápfeszültséget, áramot és a mechanikai akadályokat, mielőtt új impulzust adsz.
4. Rendellenes működésnél `stop all`; sikertelen PWM-stopnál a motortáp leválasztása
   szükséges, mert a firmware nem tudja a kimenet fizikai állapotát visszamérni.
