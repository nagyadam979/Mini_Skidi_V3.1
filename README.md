# Mini Skidi V3.1

ESP32-C3 SuperMini firmware egy DIY RC mini csúszókormányzású rakodóhoz (skid steer),
a [ProfessorBoots MiniSkidi 3.0](https://www.printables.com/model/721244-3d-printed-rc-skidsteer-v30)
alapján, 1S Li-ion tápellátással, TB6612FNG/DRV8833 motorvezérlőkkel és két szervóval.

A mechanika (STL) nem része ennek a repónak: az eredeti modell a fenti Printables-oldalon,
a szerző saját licencével érhető el. Az eredeti firmware: https://github.com/ProfBoots/MiniSkidi-V3.0

## Dokumentáció

- [`Mini_Skidi_V3.1_projekt_doksi.md`](Mini_Skidi_V3.1_projekt_doksi.md) – alkatrészek, bekötés, lábkiosztás
- [`SMOKE_TEST.md`](SMOKE_TEST.md) – a smoke-test firmware használata, telefonos BLE, WiFi, OTA, hibamonitor
- [`TESZT_KODOK_TERVE.md`](TESZT_KODOK_TERVE.md), [`INTERAKTIV_MOTORVEZERLES_TERV.md`](INTERAKTIV_MOTORVEZERLES_TERV.md), [`IMPLEMENTACIOS_ATADAS.md`](IMPLEMENTACIOS_ATADAS.md) – tervek és átadási jegyzetek

## Beállítás

Az alapértelmezett firmware közvetlenül a telefonhoz csatlakozik BLE-n.
A párosítás és a konzol használata a [telefonos útmutatóban](SMOKE_TEST.md#telefonos-ble)
van. A `hotspot on` BLE- vagy USB-parancs indítja a `Mini-Skidi-Service` szerviz-hotspotot,
az OTA-t, a TCP-konzolt és az UDP-hibamonitort. A robot nem csatlakozik routerhez;
a normál vezérlés BLE-n működik, a WiFi bekapcsoláskor ki van kapcsolva.
A hotspot és az OTA külön jelszava helyi fájlokban van.

```sh
cp include/secrets.example.hpp include/secrets.hpp   # szerviz-hotspot jelszava, OTA-jelszó
cp secrets.ini.example secrets.ini                   # OTA-feltöltés jelszava (egyezzen az előzővel)
```

`include/secrets.hpp` nélkül a BLE és az USB-konzol működéséhez elegendőek az alapbeállítások.
A hotspothoz állítsd be a `MINI_SKIDI_SERVICE_AP_PASSWORD` értékét (8–63 karakter);
hiányzó jelszóval a hotspot nem indul el. A webappban a **Diagnosztika** lenyitásakor
közvetlenül elérhető a **Szerviz-Wi-Fi bekapcsolása** és **Szerviz-Wi-Fi kikapcsolása**
gomb. Csatlakozás után az ESP címe `192.168.4.1`.

## Androidos BLE-webapp

A [Mini Skidi webapp](https://nagyadam979.github.io/Mini_Skidi_V3.1/)
állapotlekérésre, egyszeri motor- és szervópróbára, valamint az összes kimenet
leállítására használható. Nyisd meg androidos Chrome-ban, és válaszd a
**Kapcsolódás** gombot. Az oldal bejelentkezés nélkül megnyitható.
Új telefonon az Android a firmware [USB-konzolján lekérhető hatjegyű párosítási
kódot](SMOKE_TEST.md#telefonos-ble) kérheti. A telefon és a robot közötti
kapcsolat BLE-n működik. Az első online megnyitás után a felület offline is
betölthető, és a Chrome menüjéből a kezdőképernyőre tehető.

A `webapp/dist/` a statikus forrás és a kiszolgálandó könyvtár. A BLE-átvitel
és az offline betöltés célzott ellenőrzése a `node --test webapp/ble.test.mjs`
paranccsal futtatható.

A telefonos elrendezés valódi böngészős regressziótesztje a
`node --test webapp/layout.test.mjs`. Ehhez külön telepített Playwright és annak
Chromium böngészője szükséges (`playwright install chromium --only-shell`);
a projekt nem telepít új futásidejű függőséget. Meglévő külső telepítés esetén
a `PLAYWRIGHT_MODULE` a Playwright csomag könyvtárára állítható.
A teszt a látható terület 10%-os csökkenését, visszaállását, forgatást és nagyobb
betűméretet ellenőriz; valódi telefonos címsor- és billentyűzetanimációt nem emulál.

## Fordítás, feltöltés, tesztek

```sh
pio run -t upload                              # BLE-firmware feltöltése USB-n
pio run -e esp32-c3-supermini-ble-ota -t upload # BLE-firmware frissítése aktív OTA-val
python3 test/run_smoke_tests.py                 # natív firmware-teszt (C++17, ASan/UBSan)
python3 -m unittest test/monitor_test.py        # hibamonitor tesztjei
```

## Licenc

MIT – lásd a [LICENSE](LICENSE) fájlt. A ProfessorBoots MiniSkidi modellre és eredeti
firmware-re a saját licencük vonatkozik.
