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
A párosítás menete és a BLE-parancsok a [smoke-teszt útmutatóban](SMOKE_TEST.md#telefonos-ble)
vannak. A külön WiFi/OTA szervizmód hitelesítő adatai nincsenek verziókezelve:

```sh
cp include/secrets.example.hpp include/secrets.hpp   # WiFi SSID/jelszó, OTA-jelszó
cp secrets.ini.example secrets.ini                   # OTA-feltöltés jelszava (egyezzen az előzővel)
```

`include/secrets.hpp` nélkül a firmware placeholder értékekkel fordul (a tesztek így is futnak),
de a robot nem csatlakozik hálózatra.

## Fordítás, feltöltés, tesztek

```sh
pio run -t upload                              # BLE-firmware feltöltése USB-n
pio run -e esp32-c3-supermini-smoke -t upload   # WiFi-firmware feltöltése USB-n
pio run -e esp32-c3-supermini-ota -t upload     # OTA, a secrets.ini jelszavával
python3 test/run_smoke_tests.py                 # natív firmware-teszt (C++17, ASan/UBSan)
python3 -m unittest test/monitor_test.py        # hibamonitor tesztjei
```

## Licenc

MIT – lásd a [LICENSE](LICENSE) fájlt. A ProfessorBoots MiniSkidi modellre és eredeti
firmware-re a saját licencük vonatkozik.
