# Mini Skidi V3.1 – Projekt dokumentáció

DIY RC mini csúszókormányzású rakodó (skid steer) a ProfessorBoots MiniSkidi 3.0 alapján,
1S Li-ion tápellátással és saját alkatrészekkel módosítva.

Utolsó frissítés: 2026-08-30

---

## 1. Alap modell

- **Modell:** ProfessorBoots MiniSkidi 3.0
- **Ingyenes STL-ek:** https://www.printables.com/model/721244-3d-printed-rc-skidsteer-v30 (ProfessorBoots profil: további modellek)
- **Eredeti kód (Arduino/ESP32):** https://github.com/ProfBoots/MiniSkidi-V3.0 – ezt kell a TB6612-höz illeszteni (4. szakasz)
- **Építési kurzus (workshop):** https://professorboots.com/a/members → "How To Build: MiniSkidi 3.0"
- **Vezérlés:** ESP32 (WiFi/Bluetooth, telefonról vagy PC-ről)
- Megjegyzés: a STEP fájlok (könnyebb módosításhoz) a workshop tagsággal érhetők el; az STL-ek ingyenesek.

## 2. Alkatrészlista

### 2.1 Megvan ✔ (állapot: 2026-08-30)

| Alkatrész | Típus | Darab | Megjegyzés |
|---|---|---|---|
| Motorvezérlő (hajtás) | TB6612FNG modul | 1 | hestore prod_10047992 – a 2 hajtómotorra (4.0 szakasz) |
| Motorvezérlő (kar) | DRV8833 modul | 1 | két csatorna párhuzamosítva (4.1 szakasz) |
| Karmotor | N20-06-30 (6V, 30RPM, **147mNm**) | 1 | hestore prod_10042774 – kar emelése |
| Szervó (kanál) | MG90S-180 (fém fogaskerék) | 1 | hestore prod_10035810 |
| Villaszervó | MS/SG90-180 (műanyag fogaskerék) | 1 | hestore prod_10031188 – pozicionálás (terhelés nincs) |
| Agy | ESP32-C3 SuperMini | 1 | lábkiosztás: 4.2 szakasz |
| Boost konverter | STUP-SX1308 | 1 | hestore prod_10042081 – 2,5–28V step-up, 2A kapcsolóáram (≈1,2–1,3A kimenet 5V-on) |
| Elkó | 1000 µF / 10–16V | 1 | 5V sín puffer – **kötelező!** |
| Kerámia kondi | 100 nF | 3+ | motorkapcsokra, zajszűrés |
| Akkumulátor | EVE INR-18650-35V (3,6V / 3500mAh) | 1 | 8–10A-es cella, bőven elég |
| Akkutartó | 1 X 18650 W | 1 | hestore prod_10037457 – ne kelljen cellára forrasztani |
| Töltő | TP4056 modul | 1 | 1S Li-ion töltés |
| Buck-boost modul | (meglévő) | 1 | tartalék / alternatív táp |
| ~~Hajtómotor (régi)~~ | N20-03-60 (3V, 60RPM, 17mNm) | 2 | **kevésnek bizonyult** (lásd mérés lent) – tartaléknak marad |

### 2.2 Megrendelve (2026-08-30, HESTORE)

| Alkatrész | Cikkszám / link | Darab | Cél |
|---|---|---|---|
| Hajtómotor (új) | **N20-06-60** – hestore.hu/prod_10042821.html | 2 | 6V, 60RPM, **98mNm** – a 3V-osok cseréje; 5V-on ~50RPM / ~82mNm, 100% duty |

**Miért a csere (mérés, 2026-08):** az összerakott lánctalpas hajtás a 3V-os motort már
üresben (levegőben forgatva) 150 mA-re terhelte – a motor max árama 100 mA, azaz a lánc
egyedül elvitte a teljes névleges nyomatékot, menetre/fordulásra semmi nem maradt.
Motor nélkül a fogaskerekes áttétel ~60 mA-nek felelt meg, tehát a súrlódás nagyja a
lánctalpban van (láncfeszesség lazítása, zsírzás, bejáratás ettől még ajánlott).
A 06-60 ugyanahhoz a nyomatékhoz kevesebb áramot húz (nagyobb áttétel), így az
áram-költségvetésbe is jobban belefér.

### 2.3 Opcionális / ellenőrizni, hogy van-e itthon

- Schottky dióda (1N5819 / SS34) – programozáskor a boost 5V és az USB ütközése ellen (6. szakasz)
- Főkapcsoló, **min. 3A** (akkuági áram csúcsban ~2A – a 2A-s kapcsoló kevés!)
- Tartalék szervó (MG90S vagy SG92R) és +1 db N20-06-60 tartaléknak
- Szilikon vezeték (24–26 AWG), zsugorcső, JST-XH csatlakozópárok (bontható motorcsatlakozás)

**Cellavédelem ellenőrizve:** a rendszer kapott külön cellavédelmet. Töltés közbeni üzemhez külön
power-path/load-sharing megoldás szükséges, enélkül a gép legyen kikapcsolva.

Alternatívák, ha kell:
- Erősebb/gyorsabb hajtás helyett több nyomaték: N20-06-50 (50RPM, 147mNm) – hestore.hu/prod_10042820.html
- Erősebb villaszervó: SG92R-180 (2,5 kg/cm, karbon fogaskerék)
- Nagyobb boost (ha a SX1308 kevés lenne): XL6009-UD – hestore.hu/prod_10048609.html (4A, EN lábbal, de nagy méretű)

## 3. Tápellátás-architektúra

```
[EVE 18650 3,6V] ──┬── [TP4056] ← USB-C töltés
                   │
                   └── [STUP-SX1308 boost → 5V] ──┬── ESP32 5V/VIN láb (belső LDO → 3,3V)
                              │                    ├── TB6612 VM (motortáp)
                        [1000µF elkó]              ├── DRV8833 VCC (kar; egyetlen tápláb)
                                                   ├── MG90S + SG90 szervók
                                                   └── (LED-ek)
                   TB6612 VCC (logika) ← ESP32 3,3V
                   Minden GND közös!
```

**Miért így:**
- Az ESP32 devkit saját LDO-ja (5V→3,3V) természetes szűrő: a motor-/szervótüskék nem jutnak el a magig, amíg az 5V sín 4,5V fölött marad.
- Boost topológia sajátosság: túlterhelésnél a kimenet nem esik nullára, csak az akkufeszültségre (~3,3–4V) – a rendszer nem áll le, csak "elgyengül".
- 5V-on a szervók teljes nyomatékot adnak, a TB6612 spec-en belül van.

**Áram-költségvetés (5V sín):**
| Fogyasztó | Tipikus | Csúcs |
|---|---|---|
| 2× hajtómotor (~60% duty) | 150–250 mA | stall: 2× ~0,3–0,5A (ritka) |
| Karmotor (N20-06-30) | 100–200 mA | stall: ~0,5–0,7A ← **szoftveres védelem kell!** |
| Kanálszervó (MG90S) | 20 mA állva | 150–300 mA mozgásban |
| Villaszervó (SG90) | elhanyagolható | ~100 mA |
| ESP32 (WiFi) | 150–250 mA | ~400 mA csúcs |
| **Összesen** | **0,6–1 A** | ~1,5 A rövid ideig |

SX1308 becsült folyamatos kimenete 3,7→5V-nál: ~1,2 A. Ezt a konkrét modulon terheléses
méréssel kell igazolni. Az 1000µF kondenzátor a nagyon rövid tranzienseket csillapítja, de
nem fedez tartós motor-/szervóáram-csúcsot és nem helyettesíti a megfelelő boost méretezését.

**B-terv (ha élesben mégis beesne a sín, jele: szervórángás):** a TB6612 VM lábát egy vezeték átkötésével az akkura tesszük a boost helyett. Semmi mást nem kell átépíteni.
Megjegyzés (2026-08-30): a 6V-os N20-06-60 hajtómotorokkal a B-terv gyengébb opció lett –
3,7–4,2V a 6V-os motornak csak 60–70%. Motorcsere után a VM maradjon a boost 5V-ján,
a B-terv csak vészmegoldás.

## 4. Motorvezérlés

### 4.0 Hajtómotorok – TB6612 (DRV8833-stílusban vezérelve)

A ProfessorBoots kód DRV8833-ra íródott, csatornánként két digitális iránybemenettel.
A V3.1 ezeket PWM-képes bemenetként használja. A TB6612 illesztése:
- **PWMA, PWMB és STBY lábakat fixen HIGH-ra kötni** (3,3V-ra)
- Az AIN1/AIN2, BIN1/BIN2 lábakat vezérli az ESP32 PWM-mel → így a TB6612 pontosan úgy viselkedik, mint a DRV8833
- A GPIO-kiosztás mellett új PWM-, rámpa-, timeout- és fault-kezelő réteg kell
- TB6612 VCC (logika) = 3,3V az ESP32-ről; VM = 5V a boostról

Megjegyzés: a Toshiba adatlap szerint a TB6612 VM már 2,5V-tól működik – a modulon feltüntetett
4,5V konzervatív ajánlás. (Fontos a B-tervnél: akkuról, 3,7–4,2V-on is megy.)

### 4.1 Karmotor – DRV8833, két csatorna párhuzamosítva

A karmotor (N20-06-30) külön DRV8833 modulról megy, a **két csatornát párhuzamosítva**
(a DRV8833-nál ez a TI adatlap szerint hivatalosan támogatott üzemmód). Így csatornánkénti
1,5A helyett az IC megfelelő tokozásában legfeljebb ~3A adatlap szerinti folyamatos áram
érhető el. A konkrét modul határa a chip tokozásától, a NYÁK rézfelületétől és a hűtéstől
függ; a karmotor ~0,5–0,7A becsült stall-áramát ezért terhelés alatt is meg kell mérni.

**Bekötés (a modul feliratai szerint):**

Kimenetek (motor felé):
- OUT1 + OUT3 összekötve → motor egyik kapcsa
- OUT2 + OUT4 összekötve → motor másik kapcsa

Bemenetek (ESP32 felé):
- IN1 + IN3 összekötve → egyik GPIO (PWM)
- IN2 + IN4 összekötve → másik GPIO (PWM)

Egyéb lábak:
- **EEP (sleep):** a J1 forrasztási jumpert zárni kell a modulon („Device enable") –
  enélkül a chip alszik. Ha nincs jumper, az EEP lábat 3,3V-ra kötni.
- **ULT (fault):** open-drain hibajelzés (túlmelegedés/túláram → LOW). Maradhat bekötetlen,
  vagy a GPIO20-ra belső felhúzással (lásd 4.2).
- **VCC:** 5V sín (a 2,7–10,8V tartományba belefér), GND közös mindennel. A DRV8833-nak
  a TB6612-vel ellentétben **nincs külön logikai tápja**: ez az egy VCC hajtja a kimeneteket
  és a logikát is. Ha nincs bekötve vagy 2,7V alá esik, az UVLO minden kimenetet letilt,
  és bekötetlen ULT mellett az ESP semmilyen hibát nem lát.

**Szabályok:**
- A két csatorna bemeneteit **fizikailag össze kell kötni** – ugyanarról a GPIO-ról kapják
  a jelet, hogy a két félhíd tökéletesen szinkronban kapcsoljon. Soha nem két külön GPIO-ról
  szoftverből!
- A párosítás kötött: IN1/IN2 ↔ OUT1/OUT2, IN3/IN4 ↔ OUT3/OUT4 – a fenti keresztkötést
  nem szabad felcserélni (pl. OUT1-et OUT4-gyel összekötni tilos).
- Csak **egyazon chip** két csatornája párhuzamosítható, két külön modul nem.
- A 100 nF kerámia ugyanúgy a motor kapcsaira megy, a párhuzamosítás ezen nem változtat.
- Az eredeti kód két digitális IN lábas vezérlési logikája elektromosan illeszkedik, de a
  V3.1 PWM-, rámpa-, timeout- és fault-kezelése új motorvezérlő réteget igényel.

### 4.2 ESP32-C3 SuperMini – lábkiosztás

Az agy **ESP32-C3 SuperMini** (a WROOM devkit helyett, méret miatt). Használható lábak:
GPIO 0–10, 20, 21 (a 20/21 UART, de szabad, mert a programozás natív USB-n megy).

Kiosztás (2026-08-16, fizikai pinsorok szerint; PCB-nként egy oldal: bal = DRV8833 (kar),
jobb = TB6612 (hajtás) + szervók):

**Bal oldali pinsor** (5V, GND, 3V3 alatt fentről lefelé: GPIO4, 3, 2, 1, 0) – DRV8833:

| GPIO | Funkció | Megjegyzés |
|---|---|---|
| 4 | DRV8833 IN1+IN3 – karmotor | párhuzamosított csatornák, rögtön a 3V3 alatt |
| 3 | DRV8833 IN2+IN4 – karmotor | |
| 2 | NE használd | strapping láb |
| 1 | Kanálszervó (MG90S) jel | 50 Hz LEDC; 2026-12-07 óta (előtte GPIO20) |
| 0 | Villaszervó (SG90) jel | 50 Hz LEDC; 2026-12-07 óta (előtte GPIO21) |

**Jobb oldali pinsor** (fentről lefelé: GPIO5, 6, 7, 8, 9, 10, 20, 21) – TB6612 + szervók:

| GPIO | Funkció | Megjegyzés |
|---|---|---|
| 5 | TB6612 AIN1 – bal hajtás | egymás mellett |
| 6 | TB6612 AIN2 – bal hajtás | |
| 7 | TB6612 BIN1 – jobb hajtás | |
| 8 | Beépített LED (státusz) | invertált logika, strapping – csak LED-nek |
| 9 | NE használd | BOOT gomb |
| 10 | TB6612 BIN2 – jobb hajtás | a GPIO7 párja (LED/BOOT átugorva) |
| 20 | DRV8833 ULT (fault) bemenet | opció, belső felhúzással; 2026-12-07 óta (előtte GPIO1) |
| 21 | Szabad | UART0 TX: indításkor a ROM-üzenetek kimennek rajta, szervóra nem jó |

Megjegyzések:
- **A GPIO20/21 a C3 UART0 lábai (RX/TX).** Amíg a program nem fogja őket (ESP táp nélkül,
  indulás, újraindulás), lebegnek vagy HIGH-ok, és indításkor a ROM-bootloader üzenetei is
  kimennek a TX-en (GPIO21 = villa). A szervók ilyenkor maguktól mozoghatnak (2026-12-07,
  labortápos próbán megfigyelve). Ezért 2026-12-07-én a szervójeleket a GPIO1 (kanál) és
  GPIO0 (villa) lábra tettük, a hibabemenetet pedig a GPIO20-ra.
  Részletek: SMOKE_TEST.md, „Szervó-hibaesetek”.
- Így a DRV8833 minden vezetéke (IN-ek + ULT) a bal oldalra, a TB6612 mind a négy
  vezérlőlába a jobb oldalra fut – PCB-nként egy kábelköteg.

**PWM-csatorna korlát (fontos!):** a C3 chipben csak **6 LEDC PWM-generátor** van
(a sima ESP32-ben 16). A projektnek 8 PWM-képes láb kell (3 DC motor × 2 IN láb + 2 szervó),
de egyszerre csak 5 PWM jel él: egy DC motornál mindig csak az aktív irány IN lábán megy PWM,
a másik LOW. A korlát tehát hardveres (ennyi generátor van a szilíciumban – bármelyik GPIO-ra
irányítható, de max 6 egyszerre), a megkerülés szoftveres: **irányváltáskor a kód átteszi
a PWM-et a másik IN lábra** (`ledcDetach` + `ledcAttach`, Arduino core 3.x). Így 3 motorcsatorna
+ 2 szervócsatorna = 5 ≤ 6, belefér.

**C3-specifikus megjegyzések:**
- A SuperMini 5V lába közvetlenül az USB 5V-ra köt → **programozáskor a boostot kötelező
  leválasztani** (vagy Schottky dióda a boost felől) – lásd 6. szakasz, itt hangsúlyosabb.
- A ProfessorBoots WiFi-s webes vezérlés megy C3-on is, de a GPIO kiosztást és a LEDC
  hívásokat át kell írni a fentiekre.
- Némelyik olcsó C3 SuperMini klónnak gyenge az antennaillesztése – beltéri pár méterre jó,
  de ha rángat a kapcsolat, előbb a boardra gyanakodj, ne a kódra.

## 5. PWM beállítások (ESP32 LEDC)

| Paraméter | Érték | Miért |
|---|---|---|
| PWM frekvencia | **20–25 kHz** | hallható tartomány felett; a motor induktivitása kiátlagolja → a motor az átlagfeszültséget "érzi" |
| Felbontás | 8 bit (0–255) | elég finom, egyszerű |
| Hajtómotorok max duty | **100%** (N20-06-60 csere után) | 6V-os motor 5V-on eleve alul van hajtva – PWM-limit nem kell |
| ~~Régi 3V-os motorokkal~~ | ~~~170/255 (≈66–70%), boost 85–90% röviden~~ | csak ha valaha visszakerülnének |
| Karmotor (6V-os) max duty | 100% | 5V-on eleve alul van hajtva |

**Szoftveres védelmek (kötelező):**
1. **Karmotor végállás-védelem:** timeout a karmozgásra (pl. max 3–4 mp folyamatos emelés)
   vagy csökkentett duty a végállások közelében. Ez az egyetlen komponens, ami tartósan
   stall-áramot húzhatna.
2. **Rámpázott indítás** minden motorra és szervóra – a csúcsáramok ne essenek egybe.
3. **Szervó végállás-ráhagyás:** a szervókat ne told ki a mechanikai végállásig, hagyj 5–10°-ot
   (különösen a műanyag fogaskerekes SG90-nél). 2026-12-07 óta nincs szoftveres kalibrált határ
   (a becsült szög elcsúszott), ez a kezelő felelőssége.
4. ~~Amikor szervó mozog, a hajtómotorok dutyját érdemes ideiglenesen limitálni.~~ 2026-12-07 óta
   a DC motorok és a szervók egyszerre, limit nélkül járhatnak (a mért összáram 52 mA alatt maradt).

**Vezérlés (2026-12-07):** a PWA-ban fekvő, egy képernyős elrendezés; hajtásjoystick (5 fokozat
40–100%, arcade keverés, helyben fordulás csak |x| ≥ 0,95 és |y| ≤ 0,45 mellett), kar- és két
szervójoystick. Firmware-parancsok: `drivejog` (300 ms holtember) és `servojog` (2 számlálós
lépés, 550 ms tartás). Részletek: SMOKE_TEST.md.

## 6. Hardveres apróságok

- **100 nF kerámia** minden motor kapcsai közé (kefezaj-szűrés, WiFi-t védi)
- **1000 µF elkó** a SX1308 kimenetére, a TB6612/szervók közelébe
- **Nagy elkót (µF-os) SOHA nem a H-híd kimenetére** – csak a tápsínre!
- **Minden GND közös** (akku, boost, TB6612, szervók, ESP32)
- **Programozáskor:** USB és boost 5V egyszerre ne táplálja az ESP32-t
  (boost lekapcsolása, vagy Schottky dióda a boost felől az 5V lábra)
- Cellára forrasztás helyett akkutartó vagy ponthegesztett fül

## 7. Szereposztás összefoglaló

| Funkció | Alkatrész | Táp | Duty limit |
|---|---|---|---|
| Bal hajtás | N20-06-60 (6V, 98mNm) | 5V sín | 100% |
| Jobb hajtás | N20-06-60 (6V, 98mNm) | 5V sín | 100% |
| Kar emelés | N20-06-30 (6V) | 5V sín | 100% + timeout védelem |
| Kanál billentés | MG90S-180 (fém) | 5V sín | rámpázva |
| Villa pozíció | MS/SG90-180 (műanyag) | 5V sín | rámpázva + végállás-ráhagyás |
| Agy | ESP32-C3 SuperMini | 5V → saját LDO | – |

## 8. Nyomtatási jegyzetek (ProfessorBoots ajánlás)

- PLA, moduláris részek (gém, kanál, alváz külön)
- ~35 óra összes nyomtatási idő
- Fogaskerekes részeknél (N20 pinion, fogasléc) a tűréseken NE változtass
- N20 ház (26×10×12mm) és 3mm D-tengely minden variánsnál azonos → a motorcsere
  nem igényel modell-módosítást

## 9. TODO / nyitott kérdések

- [x] Hestore rendelés leadva (2026-08-30): 2× N20-06-60 hajtómotor
- [ ] Megjött rendelés: hajtómotorok cseréje (drop-in, modell-módosítás nem kell – 8. szakasz)
- [ ] Lánctalp: feszesség lazítása, fogaskerekek zsírzása (szilikon/PTFE), bejáratás terhelés nélkül
- [x] ESP32 típus eldöntve: **ESP32-C3 SuperMini** (lábkiosztás: 4.2)
- [x] Külön cellavédelem biztosítva
- [ ] Töltés alatti üzem tiltása vagy külön power-path/load-sharing áramkör kialakítása
- [ ] STL-ek letöltése, szeletelés
- [ ] Saját módosítások megtervezése (akkutartó? SX1308 + TP4056 fészek?)
- [ ] Kód: GPIO kiosztás a 4.2 táblázat szerint, LEDC 20kHz + duty-limitek, kar-timeout,
      irányváltásnál ledcDetach/ledcAttach csere (C3: max 6 LEDC csatorna!)
- [ ] Első felpróbálás: szervórángás figyelése terhelés alatt → ha van, B-terv (VM az akkura)
- [x] Szervójelek le a GPIO20/21 UART-lábakról: kanál GPIO1, villa GPIO0, fault GPIO20 (2026-12-07)
- [x] Villa nem áll meg elengedésre: a 3 s-os helyzettartás okozta → 550 ms (2026-12-07)
- [x] Darabos szervómozgás: 16 számlálós lépés → 2 (2026-12-07)
- [x] Joystickos hajtás és kar, motorok + szervók egyszerre, fekvő app (2026-12-07)
- [ ] Panelpróba az új vezérléssel: előre/hátra irány, kanyar nem tükrözött-e, egyidejű mozgatás
