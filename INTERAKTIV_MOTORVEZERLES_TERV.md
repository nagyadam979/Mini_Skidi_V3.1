# Interaktív, motoronkénti kézi vezérlés – implementációs terv

> Történeti fejlesztési terv. A jelenlegi firmware parancsai, korlátai és WiFi/OTA
> működése a [SMOKE_TEST.md](SMOKE_TEST.md) szerint érvényes; az alábbi korábbi
> fázisutasítások és időkorlátok nem a futó implementáció leírásai.

## Cél

A jelenlegi rövid impulzusos smoke test helyett soros konzolról, explicit parancsokkal
lehessen külön vezérelni a bal hajtómotort, a jobb hajtómotort és a karmot. Bekapcsoláskor
és reset után egyik motor se induljon el automatikusan.

## Parancsok

```text
motor left forward 20 1000
motor left reverse 20 1000
motor right forward 20 1000
motor right reverse 20 1000
motor arm up 20 200
motor arm down 20 200
stop left
stop right
stop arm
stop all
status
help
```

A két szám a duty százaléka és az időkorlát ezredmásodpercben. Egy motor új parancsa csak
az adott motort módosítsa; ne állítsa le automatikusan a másik két motort. A `stop all`
mindig azonnali, globális vészleállítás legyen.

## Kötelező működés

1. A `src/main.cpp` impulzusteszt-logikáját nem blokkoló, motoronként külön állapotgépre
   kell cserélni.
2. A bal és jobb TB6612-motor egymástól függetlenül kaphasson parancsot. A karmotor a
   GPIO4/GPIO3 DRV8833-kimenetet használja.
3. Minden motor saját lejárati idővel álljon le. Végtelen idejű parancs ne legyen; hosszabb
   kézi mozgatáshoz a vezérlő ismételje a parancsot.
4. Hajtásoknál maradjon konfigurálható irányinverzió, 20 kHz PWM, rámpázás és biztonságos
   irányváltás: duty 0, detach, mindkét bemenet LOW, holtidő, új PWM, majd rámpa.
5. A karmotor alapkorlátja 20% / 200 ms, abszolút maximuma 30% / 500 ms legyen, amíg nincs
   végálláskapcsoló és terheléses mérés.
6. Hibás parancs ne indítson mozgást. Aktív LOW DRV8833 fault esetén minden DC-motor
   azonnal álljon le, és csak új, érvényes parancs indíthassa újra.
7. A `status` motoronként írja ki az irányt, tényleges duty-t, hátralévő időt és a fault
   állapotát. A `help` a fenti konkrét példákat is jelenítse meg.
8. A szervók és a WiFi ebben a módosításban továbbra se legyenek inicializálva.

## Elfogadási ellenőrzés

- Reset után GPIO3, GPIO4, GPIO5, GPIO6, GPIO7 és GPIO10 LOW.
- A bal motor parancsa nem mozgatja és nem állítja le a jobb motort vagy a karmot.
- A `stop left`, `stop right` és `stop arm` csak a megnevezett motort állítja le.
- A `stop all`, fault és timeout minden érintett kimenetet LOW-ra tesz.
- Irányváltáskor egy H-híd két bemenete soha nem aktív egyszerre.
- Üres, hibás, túl hosszú vagy tartományon kívüli parancs után nincs új mozgás.
- A PlatformIO build hibamentesen lefut az `esp32-c3-supermini-smoke` környezetben.

## Codex CLI implementáló prompt

> Olvasd el az `INTERAKTIV_MOTORVEZERLES_TERV.md`, `SMOKE_TEST.md`,
> `Mini_Skidi_V3.1_projekt_doksi.md`, `src/main.cpp` és `include/smoke_config.hpp`
> fájlokat. A rövid, csak bal/jobb impulzustesztet alakítsd át nem blokkoló, soros
> konzolos kézi motorvezérléssé a tervben megadott pontos parancsokkal. A bal, jobb és
> karmotor külön állapotot, külön stopot és külön timeoutot kapjon; egy motor parancsa ne
> állítsa le a többit. Tartsd meg a biztonságos bootot, a PWM-irányváltási holtidőt, a
> rámpázást, az irányinverziót, a globális fault-stopot és a `stop all` vészleállítást.
> Ne inicializáld a szervókat vagy a WiFi-t. Frissítsd a soros helpet és a `SMOKE_TEST.md`
> leírást, fordítsd le PlatformIO-val, és javíts minden buildhibát. Hardverre ne töltsd fel.
