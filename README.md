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
van. A `monitor on` BLE- vagy USB-parancs indítja a WiFi-t, az OTA-t, a TCP-konzolt
és az UDP-hibamonitort. A WiFi és az OTA hitelesítő adatai helyi fájlokban vannak.

```sh
cp include/secrets.example.hpp include/secrets.hpp   # WiFi SSID/jelszó, OTA-jelszó
cp secrets.ini.example secrets.ini                   # OTA-feltöltés jelszava (egyezzen az előzővel)
```

`include/secrets.hpp` nélkül a BLE és az USB-konzol működéséhez elegendőek az alapbeállítások.
A WiFi monitor módhoz töltsd ki a hálózati adatokat.

## Androidos BLE-webapp

A [Mini Skidi webapp](https://mini-skidi-ble.amsmart-tech-0047.chatgpt.site)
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

## Fordítás, feltöltés, tesztek

```sh
pio run -t upload                              # BLE-firmware feltöltése USB-n
pio run -e esp32-c3-supermini-ble-ota -t upload # BLE-firmware frissítése aktív OTA-val
pio run -e esp32-c3-supermini-smoke -t upload   # automatikusan induló WiFi-s firmware USB-n
pio run -e esp32-c3-supermini-ota -t upload     # automatikusan induló WiFi-s firmware OTA-n
python3 test/run_smoke_tests.py                 # natív firmware-teszt (C++17, ASan/UBSan)
python3 -m unittest test/monitor_test.py        # hibamonitor tesztjei
```

## Licenc

MIT – lásd a [LICENSE](LICENSE) fájlt. A ProfessorBoots MiniSkidi modellre és eredeti
firmware-re a saját licencük vonatkozik.
