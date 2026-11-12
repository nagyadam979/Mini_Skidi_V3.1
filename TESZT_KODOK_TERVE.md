# Mini Skidi V3.1 – első tesztkódok terve

> Történeti fejlesztési terv. A jelenlegi firmware parancsai, korlátai és WiFi/OTA
> működése a [SMOKE_TEST.md](SMOKE_TEST.md) szerint érvényes; az alábbi korábbi
> fázisutasítások és időkorlátok nem a futó implementáció leírásai.

Ez a fájl a bekötés és a motorirányok ellenőrzésének végrehajtási terve. A tényleges
Arduino/ESP32 forráskódot a Codex CLI implementáló ágens írja meg.

## Fontos biztonsági feltételek

- Az első próbákat felemelt lánctalpakkal, terhelés nélkül kell végezni.
- Programozáskor a boost 5 V kimenete legyen leválasztva az ESP32 5V/VIN lábáról.
- A TB6612 `PWMA`, `PWMB`, `STBY` lábai legyenek fixen 3,3 V-on.
- A DRV8833 két csatornája fizikailag legyen párhuzamosítva; az `EEP` legyen engedélyezve.
- A karmotor első próbája legfeljebb rövid impulzus legyen, mert nincs végálláskapcsoló.
- Minden GND legyen közös; a 1000 µF kondenzátor a tápágon, a 100 nF kondenzátorok a motorokon legyenek.

## Rögzített GPIO-kiosztás

| Funkció | GPIO |
|---|---:|
| Karmotor IN1+IN3 | 4 |
| Karmotor IN2+IN4 | 3 |
| DRV8833 ULT/fault | 1 |
| Tartalék, nincs használva | 0 |
| Bal hajtás AIN1/AIN2 | 5 / 6 |
| Jobb hajtás BIN1/BIN2 | 7 / 10 |
| Kanálszervó MG90S | 20 |
| Villaszervó SG90 | 21 |
| Beépített LED | 8 |

GPIO2 és GPIO9 ne kerüljön használatba. A PWM-kezelésnek ESP32-C3-on legfeljebb
6 LEDC-generátort szabad aktívan használnia; irányváltáskor az aktív IN-lábra kell
áttenni a PWM-et, a másik IN-lábat LOW-ra állítva.

## Tesztlépések

### 0. Táp- és indulási teszt

Indítás után a firmware ne mozdítsa meg a motorokat és a szervókat. Soros monitoron
jelezze a GPIO-kiosztást és a DRV8833 fault állapotát. A motor-
kimenetek legyenek LOW/disabled állapotban. Ebben a fázisban a szervókat és a WiFi-t
még inicializálni sem szabad. GPIO0 használaton kívül marad; nincs akkufeszültség-mérés.

### 1. Hajtómotorok külön-külön

Alacsony, kb. 20–25%-os duty-val csak az egyik oldalt indítsa 300–500 ms-ra, majd
álljon le. Ezután a másik oldalt ugyanígy. A teszt minden lépés előtt várjon új
parancsot vagy külön start gombot; ne legyen automatikus ismétlődő mozgás.
A firmware legfeljebb 1 másodperces parancs-watchdog után állítsa le az összes DC-motort,
és watchdog/fault után ne induljon újra új explicit parancs nélkül.

Rögzítendő megfigyelések:

- bal motor előre / hátra tényleges mozgásiránya;
- jobb motor előre / hátra tényleges mozgásiránya;
- indulási bizonytalanság vagy akadozás;
- tápfeszültség-esés és rendellenes melegedés.

### 2. Skid-steer irányteszt

Az előre parancs alatt mindkét lánctalpnak előre kell hajtania. A hátra parancs alatt
mindkettőnek hátra. Jobbra forduláskor a bal oldal előre, a jobb oldal hátra; balra
forduláskor ennek a fordítottja. Ha valamelyik oldal fordítva működik, a szoftveres
irányinverziót egyetlen konfigurációs konstanssal lehessen megfordítani.

### 3. Karmotor impulzusteszt

Mindkét irányban csak 100–200 ms-os impulzus, legfeljebb 25–30% duty-val. Ezután
azonnali leállás és legalább 1 s szünet. A firmware-ben már ebben a tesztben is legyen
3–4 s-os abszolút timeout, fault esetén pedig azonnali tiltás.

### 4. Szervó közép- és végállás-teszt

Mindkét szervó induljon középállásban. Ezután kis lépésekben járja be a biztonságos
tartományt, mechanikai végállás előtt 5–10° ráhagyással. Ne használjon teljes 0–180°
tartományt alapértelmezésként. Az MG90S és SG90 külön kalibrációs minimum/maximum
értékeket kapjon.

### 5. Kombinált, rámpázott teszt

Csak az egyedi tesztek után: hajtás lassú rámpával, majd rövid irányváltás; a kar és
a szervók mozgása közben a hajtás duty-ja legyen korlátozva. A soros napló tartalmazza
a parancsot, tényleges duty-t és fault állapotot.

## Elfogadási feltételek

- A motorirányok konfigurációs inverzióval korrigálhatók vezetékcsere nélkül.
- Elengedett parancsnál minden DC-motor kimenete leáll.
- Karmotor-timeout után nincs újraindulás új parancs nélkül.
- A szervók nem ütköznek mechanikai végállásba.
- Nincs ESP32 újraindulás, WiFi-szakadás vagy látható szervórángás a kombinált teszt alatt.

## Codex CLI implementáló promptok

### Prompt 1 – biztonságos hardveres smoke test

> A projekt dokumentációja és a `TESZT_KODOK_TERVE.md` alapján készíts ESP32-C3 Arduino
> smoke-test firmware-t. Most csak a 0–1. tesztlépést valósítsd meg: induláskor minden
> kimenet tiltva legyen, soros konzolon legyen egyértelmű állapotnapló, és külön-külön
> lehessen rövid, 20–25%-os duty impulzust adni a bal és jobb hajtómotorra. Ne mozgasd
> automatikusan a gépet. Használd a rögzített GPIO-kiosztást, kezeld helyesen a C3
> LEDC-korlátját, és adj hozzá fordítási ellenőrzést.

### Prompt 2 – iránytérkép és skid-steer

> Az előző smoke-testre építve adj hozzá konfigurálható bal/jobb motorirány-inverziót,
> előre/hátra/jobbra/balra rövid, rámpázott tesztparancsokat és biztonságos stopot.
> A karmot és a szervókat még ne mozgasd. A teszt minden mozdulat előtt kérjen
> explicit soros parancsot, legyen duty- és időkorlát, és naplózza a tényleges GPIO/PWM
> állapotot.

### Prompt 3 – kar és szervók

> Az elfogadott hajtástesztre építve add hozzá a DRV8833 párhuzamos karmotor rövid,
> timeout-védett impulzustesztjét, valamint az MG90S és SG90 közép-/kalibrációs tesztjét.
> A szervók biztonságos, szűkített tartományban, rámpázva mozogjanak. Fault bemenet
> esetén azonnal tilts minden DC-motort. A hajtás és a szervók első kombinált tesztje
> maradjon kézi, explicit indítású.
