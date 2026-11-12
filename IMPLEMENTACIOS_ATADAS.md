# Mini Skidi V3.1 – tervellenőrzés és CLI-implementációs átadás

> Történeti fejlesztési terv. A jelenlegi firmware parancsai, korlátai és WiFi/OTA
> működése a [SMOKE_TEST.md](SMOKE_TEST.md) szerint érvényes; az alábbi korábbi
> fázisutasítások és időkorlátok nem a futó implementáció leírásai.

Állapot: implementálható, az alábbi pontosításokkal. Ebben a mappában jelenleg nincs
firmware vagy build-konfiguráció; az első lépés ezért egy önálló, soros konzolos smoke-test
projekt létrehozása. A webes eredeti kód átemelése csak ennek hardveres elfogadása után jön.

## Ellenőrzési eredmény

- A rögzített GPIO-kiosztás használható. GPIO2 és GPIO9 maradjon szabad; GPIO8 csak
  státusz-LED legyen.
- Az ESP32-C3 hat LEDC-csatornája elegendő: három DC-motorhoz három dinamikusan
  átkapcsolt csatorna, két szervóhoz két csatorna kell.
- Az Arduino-ESP32 3.x pin-alapú API-ját kell használni. Minden `ledcAttach`,
  `ledcDetach` és frekvenciabeállítás visszatérési értékét ellenőrizni kell.
- Irányváltás sorrendje kötelező: duty 0, PWM leválasztása, mindkét IN LOW, rövid holtidő,
  PWM csatlakoztatása az új aktív IN-re, majd rámpázás. Az inaktív IN mindig digitális LOW.
- A smoke testben a szervókat és a WiFi-t még inicializálni sem szabad. Bekapcsoláskor
  minden motor-IN először OUTPUT/LOW legyen, és csak ezután indulhat a konzol/parancskezelés.
- GPIO0 használaton kívül marad; a firmware nem végez akkufeszültség-mérést.
- A DRV8833 fault bemenet aktív LOW, ezért `INPUT_PULLUP`; fault alatt minden DC-motor
  azonnal álljon le, és csak új explicit paranccsal lehessen újraindítani.
- A karmotor 3–4 s-os abszolút timeoutja mellett parancs-watchdog is kell. A későbbi webes
  vezérlésben a kapcsolat megszakadása önmagában nem elég: elavult vezérlőparancsnál is STOP.
- Az eredeti MiniSkidi program teljes sebességű `digitalWrite` vezérlést használ. A V3.1
  motorvezérlése ezért új komponens, nem puszta pin-átnevezés.
- A DRV8833 párhuzamos üzemet a gyártó támogatja, de a modul tényleges folyamatos árama
  a chip tokozásától és a panel hőelvezetésétől függ; a „3 A folyamatos” értéket nem szabad
  automatikusan a konkrét modulra garantáltnak tekinteni.
- A külön cellavédelem biztosítva van. Töltés közbeni üzem továbbra is csak külön
  power-path/load-sharing áramkörrel engedhető.

## Megvalósítási sorrend

1. A töltés alatti üzem hardveres szabályának rögzítése; a cellavédelem már biztosítva van.
2. PlatformIO/Arduino ESP32-C3 projektváz és csak fordítást ellenőrző konfiguráció.
3. Központi pin- és biztonsági konfiguráció; boot után minden aktuátor tiltva.
4. Egyetlen újrahasznosítható DC-motor absztrakció dinamikus LEDC-irányváltással,
   rámpával, időkorláttal és irányinverzióval.
5. Soros parancskezelő a bal és jobb hajtás külön 300–500 ms-os, legfeljebb 25%-os
   impulzusához; automatikus mozgás nélkül.
6. Fault- és motorállapot-diagnosztika; fordítás és statikus ellenőrzés.
7. Csak kézi hardverteszt és elfogadás után: skid-steer, karmotor, szervók, végül WiFi UI.

## Első CLI-implementáló prompt

> Olvasd el a `Mini_Skidi_V3.1_projekt_doksi.md`, `TESZT_KODOK_TERVE.md` és
> `IMPLEMENTACIOS_ATADAS.md` fájlokat. Hozz létre a projektben egy önálló PlatformIO,
> Arduino-framework alapú ESP32-C3 SuperMini smoke-test firmware-t. Most kizárólag a 0–1.
> tesztlépést implementáld: biztonságos boot, diagnosztika, valamint explicit soros
> parancsra külön bal/jobb motor rövid előre/hátra impulzusa. Használd az Arduino-ESP32
> 3.x pin-alapú LEDC API-ját, motoronként egy dinamikusan az aktív iránylábra kapcsolt
> csatornával. Irányváltás előtt duty 0, detach, mindkét IN LOW és holtidő legyen. Legyen
> konfigurálható oldalankénti irányinverzió, 25% duty- és 500 ms időplafon, fault miatti
> azonnali globális STOP, valamint 1 s parancs-watchdog. A szervókat, karmot és WiFi-t ne
> inicializáld. GPIO0 maradjon használaton kívül; ne implementálj akkufeszültség-mérést.
> Minden LEDC-hívás hibáját kezeld. Fordítsd le a projektet, javítsd
> a fordítási hibákat, majd add meg a bekötés előtti és a kézi smoke-test ellenőrzőlistát.
> Hardverre ne tölts fel és motort ne indíts automatikusan.

## Első fázis elfogadási kapuja

- Tiszta build ESP32-C3 célra, figyelmeztetés nélküli saját forrásokkal.
- Reset után nincs impulzus egyik motor-IN lábon sem.
- Ismeretlen, hiányos vagy túl hosszú soros parancs globális STOP-ot eredményez.
- Egyszerre motoronként csak egy IN lehet PWM; irányváltáskor mindkettő LOW állapotot kap.
- Fault és watchdog után nincs automatikus újraindulás.
- A fordítási jelentés rögzíti a használt Arduino-ESP32 verziót és LEDC-csatornákat.

## Ellenőrzött elsődleges források

- Espressif Arduino LEDC API: https://docs.espressif.com/projects/arduino-esp32/en/latest/api/ledc.html
- Espressif ESP32-C3 hardvertervezési útmutató: https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32c3/schematic-checklist.html
- TI DRV8833 adatlap: https://www.ti.com/lit/ds/symlink/drv8833.pdf
- Toshiba TB6612FNG adatlap: https://toshiba.semicon-storage.com/info/datasheet_en_20141001.pdf?did=10660
- EVE INR18650/35V adatlap: https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/196/_0A30_EVE-INR18650_2D00_35V-Spec_0B30_PBRI_2D00_INR-18650-35V_2D00_D06_2D00_15_2D00_A_2D00_2023.03_2800_1_2900_.pdf
- Eredeti MiniSkidi firmware: https://github.com/ProfBoots/MiniSkidi-V3.0
