# Boreas: a szoftver működése

A Boreas egy ESP32-C3 alapú környezetfigyelő. Hőmérsékletet és páratartalmat mér, OLED kijelzőn és weboldalon mutatja, határérték átlépésekor pedig értesítést küld Teamsbe vagy e-mailben.
## Hardver

| Elem | Bekötés |
|---|---|
| ESP32-C3 | vezérlő |
| DHT11 érzékelő | adat: GPIO3, 5V, GND |
| Nyomógomb | adat: GPIO2, GND |
| SSD1306 OLED, 128×64, I2C (0x3C) | SDA: GPIO8, SCL: GPIO9, 3V3, GND |

Könyvtárak: Adafruit GFX, Adafruit SSD1306, DHT sensor library, Adafruit Unified Sensor.

## Indulás és üzemmódok

1. Az eszköz elindítja a kijelzőt és az érzékelőt, majd betölti a mentett beállításokat.
2. Ha van mentett Wi-Fi, legfeljebb 20 másodpercig próbál csatlakozni.
3. **Normál mód:** sikeres csatlakozáskor a kijelző megmutatja az IP-címet.
4. **Beállító mód:** egyébként `IoT-Setup` néven saját hálózatot és captive portált indít (192.168.4.1).

Beállító módban, mentett Wi-Fi mellett, 5 perc után újraindul, ha senki nem csatlakozott hozzá.

## Mérés és riasztás

2,5 másodpercenként mér, a hőmérsékletből 2,5 °C korrekciót levon.

| Riasztás | Bekapcsol | Kikapcsol |
|---|---|---|
| Magas hőmérséklet | ≥ 30 °C | ≤ 29 °C |
| Alacsony hőmérséklet | ≤ 15 °C | ≥ 16 °C |
| Magas páratartalom | > 56 % | ≤ 53 % |

- Csak új riasztás megjelenésekor küld üzenetet, a helyreállásról nem.
- A küldés háttérfeladatban fut, a mérés és a weboldal közben működik.
- Sikertelen küldés után 30 másodpercenként újrapróbálja, amíg a riasztás fennáll.
- Beállító módban és szenzorhiba alatt nem küld.

## Értesítési módok

| Mód | Működés |
|---|---|
| Teams | Adaptive Card üzenet webhook URL-re |
| E-mail (SMTP) | HTML levél SSL/TLS kapcsolaton (alapesetben 465-ös port) |
| E-mail (OAuth), Google | access token kérése, küldés a Gmail SMTP szerverén |
| E-mail (OAuth), Microsoft | access token kérése, küldés a Microsoft Graph API-n |

## Webes felület

| Útvonal | Funkció |
|---|---|
| `/` | főoldal; beállító módban a `/config` oldalra irányít |
| `/data` | mért értékek JSON formátumban |
| `/config` | beállítások; normál módban `admin` felhasználónév és jelszó kell |
| `/save` | mentés, majd újraindítás |

Az admin jelszót az első beállításkor kell megadni (8–63 karakter). Ugyanez lesz az `IoT-Setup` hálózat jelszava. A beállítások a flash memóriában maradnak meg.

## A kód felépítése

| Függvény | Feladat |
|---|---|
| `connectWiFi()` | beállítások betöltése, csatlakozás vagy beállító mód |
| `handleConfig()`, `handleSave()` | beállítóoldal és mentés |
| `measure()` | mérés és riasztási állapotok |
| `updateOLED()` | kijelző frissítése |
| `sendAlert()` | küldés a választott módon |
| `startTeamsSend()`, `checkTeamsResult()` | háttérben futó küldés (minden módnál) |

## Ismert korlátok

- A szerverek tanúsítványát a kód nem ellenőrzi, a beállítóoldal sima HTTP, a jelszavak titkosítás nélkül tárolódnak.
- Elfelejtett admin jelszónál a teljes flash törlése és újrafeltöltés segít.

## 3D Modell

A ház és részei [SolidCraft](https://solidcraft.io/) CAD program segítségével készültek.
