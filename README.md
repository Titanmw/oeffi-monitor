# ÖffiMonitor

Echtzeit-Abfahrtsanzeige für Wiener Öffis auf dem **ESP32-2432S028** („Cheap Yellow Display“, 2,8" 320×240 mit Touch).

Zeigt für eine wählbare Haltestelle die nächsten Abfahrten aller (oder ausgewählter) Linien – mit Linienfarben, Fahrtziel und Countdown in Minuten. Station, Linien, Helligkeit und U-Bahn-Farben werden bequem über eine Webseite am Handy eingestellt.

## Funktionen

- Live-Abfahrten über die offene Echtzeit-Schnittstelle der Wiener Linien (alle 30 s)
- Pro Linie und Richtung: nächste Abfahrt groß, übernächste klein; `*` = fährt gerade ein
- Sortiert nach nächster Abfahrt, blättert automatisch bei mehr als 8 Zeilen
- Uhrzeit per NTP (Sommer-/Winterzeit automatisch), Statuspunkt grün/rot für die letzte Abfrage
- Einstellungsseite im WLAN: Haltestellensuche, Linienfilter, Helligkeit, U-Bahn-Farben
- **3 s aufs Display drücken** → QR-Code mit dem Link zur Einstellungsseite
- Einstellungen bleiben nach einem Neustart erhalten (NVS)

## Hardware

| Teil | Details |
|---|---|
| Board | ESP32-2432S028 (ESP32-WROOM-32, 4 MB Flash) |
| Display | ILI9341, 320×240, an HSPI (MISO 12, MOSI 13, SCLK 14, CS 15, DC 2, BL 21) |
| Touch | XPT2046 an eigenem SPI (CLK 25, MISO 39, MOSI 32, CS 33, IRQ 36) |

### Gehäuse

`case.3mf` ist ein druckfertiges Projekt (Bambu Studio) des Gehäuses
**[CASE ESP32 2432S028 USB-C Module – Cheap Yellow Display (CYD) / CYD2USB](https://www.printables.com/model/793451-case-esp32-2432s028-usb-c-module-cheap-yellow-disp)**
von **Marius M** ([@MariusM_286749](https://www.printables.com/@MariusM_286749)). Es ist ein Remix von
*Case for Sunton ESP32-2432S028 2.8" TFT-Touch Board* von **Matt Wilde**.

- Passt auf die **USB-C-Variante** des Boards (CYD2USB). UART-Anschluss, SD-Karte und die beiden 4-Pin-Stecker bleiben zugänglich.
- Zum Zusammenbauen braucht man **4× M3×10 mm Senkkopfschrauben**.
- Lizenz: [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/deed.de) – Namensnennung, nicht kommerziell, Weitergabe unter gleichen Bedingungen. Das gilt auch für `case.3mf` in diesem Repo.

Die Original-Dateien (STL, Fusion 360, Rückdeckel mit und ohne LED-Ausschnitt) gibt es auf der Printables-Seite.

## Installation

Voraussetzung: [PlatformIO](https://platformio.org/) (CLI oder IDE-Plugin).

1. Konfiguration anlegen:
   ```sh
   cp include/config.example.h include/config.h
   ```
   In `include/config.h` WLAN-Name und Passwort eintragen. Die Datei steht in `.gitignore`.

2. Bauen und flashen:
   ```sh
   pio run -t upload
   ```
   Startet der Upload nicht, beim Verbinden die **BOOT**-Taste gedrückt halten.

3. Serielle Ausgabe (optional):
   ```sh
   pio device monitor
   ```

## Bedienung

1. Display **3 Sekunden gedrückt halten** – unten läuft ein gelber Fortschrittsbalken.
2. Es erscheint 5 Sekunden lang ein QR-Code. Mit dem Handy scannen, oder im Browser die angezeigte IP bzw. `http://oeffimonitor.local` öffnen.
3. Auf der Seite:
   - **Haltestelle suchen** und antippen, gewünschte **Linien** anhaken, *Speichern* – das Display lädt sofort neu.
   - **Display**: Helligkeit per Schieberegler und U-Bahn-Farben per Farbwähler. Änderungen sind sofort am Display zu sehen. *Display speichern* behält sie dauerhaft. *Standardfarben* setzt die Farben auf die Werte aus `config.h` zurück.

Handy und ÖffiMonitor müssen im selben WLAN sein.

![Einstellungsseite des ÖffiMonitor: aktuelle Haltestelle, Haltestellensuche, Helligkeit und U-Bahn-Farben](docs/webseite.png)

## Konfiguration (`include/config.h`)

| Einstellung | Bedeutung |
|---|---|
| `WIFI_SSID`, `WIFI_PASSWORD` | WLAN-Zugang |
| `STOP_QUERY` | Station beim allerersten Start, z. B. `"diva=60201320"` (Stephansplatz). Danach gilt die Auswahl von der Webseite. |
| `REFRESH_SECONDS` | Abfrageintervall (Standard 30, bitte nicht unter 15) |
| `COLOR_U1` … `COLOR_U6` | Standardfarben der U-Bahn-Linien (über die Webseite änderbar) |
| `COLOR_TRAM`, `COLOR_BUS`, `COLOR_NIGHTBUS`, `COLOR_SBAHN`, `COLOR_WLB`, `COLOR_UBAHN` | Farben der Verkehrsmittel |
| `QR_SECONDS` | Wie lange der QR-Code angezeigt wird (Standard 5) |
| `DEFAULT_BRIGHTNESS` | Helligkeit ohne gespeicherte Einstellung, 5–255 (optional, Standard 200) |

## Wie es funktioniert

```
Wiener Linien OGD ──HTTPS──► ESP32 ──► Display
                                │
                                └──HTTP──► Browser (Einstellungsseite)
```

- **Abfahrten**: Der ESP32 ruft `https://www.wienerlinien.at/ogd_realtime/monitor?diva=…` ab und liest nur die nötigen Felder aus dem JSON, das direkt aus dem Datenstrom kommt (ArduinoJson-Filter).
- **Haltestellensuche**: Die Suche läuft komplett **im Browser**. Weil wienerlinien.at keine CORS-Header sendet, reicht der ESP32 die vier statischen OGD-Dateien (`haltestellen`, `haltepunkte`, `linien`, `fahrwegverlaeufe`) unverändert als Proxy unter `/ogd/<name>.csv` durch. Der Browser verknüpft sie zu „Station → Linien“ und speichert das Ergebnis eine Woche im `localStorage`.
  Das erste Laden dauert etwa 40 s, weil insgesamt rund 2 MB durch den ESP32 laufen. Währenddessen steht die Anzeige still.
- **Linienliste**: Sie stammt aus den statischen Fahrwegen. Deshalb tauchen bei manchen Stationen auch Linien auf, die nur bei Umleitungen oder Fahrten ins Depot dort halten.

### Web-API des Geräts

| Methode & Pfad | Zweck |
|---|---|
| `GET /` | Einstellungsseite |
| `GET /ogd/<name>.csv` | Proxy für die OGD-Dateien (nur die vier oben genannten) |
| `GET /api/config` | Aktuelle Einstellungen (Station, Linien, Helligkeit, Farben) |
| `POST /api/config` | `diva`, `lines` (z. B. `U1,U3`, leer = alle) – speichert und lädt neu |
| `POST /api/display` | `brightness` (0–255), `U1`…`U6` (`#RRGGBB`), `save=1` zum dauerhaften Speichern |

Die Seite hat **keinen Passwortschutz**. Jeder im selben WLAN kann die Einstellungen ändern.

## Fehlerbehebung

| Problem | Lösung |
|---|---|
| Display bleibt weiß | In `platformio.ini` `-DILI9341_2_DRIVER` durch `-DST7789_DRIVER` ersetzen (Variante mit 2 USB-Ports) |
| Farben invertiert (schwarzer Hintergrund ist weiß) | `-DTFT_INVERSION_ON` entfernen bzw. hinzufügen |
| Rot und Blau vertauscht | `-DTFT_RGB_ORDER=TFT_RGB` bzw. `TFT_BGR` setzen |
| Bild steht auf dem Kopf | In `src/main.cpp` `tft.setRotation(1)` auf `3` ändern |
| `JSON: TooDeep` | `NestingLimit` in `fetchMonitor()` erhöhen |
| „Kein WLAN“ / roter Statuspunkt | WLAN-Daten in `config.h` prüfen, der ESP32 kann nur 2,4 GHz |
| Haltestellenliste lädt nicht | Seite neu laden, unten „neu laden“ antippen; serielle Ausgabe prüfen (`OGD …: … Bytes`) |

## Projektstruktur

```
include/config.example.h   Vorlage für die Konfiguration
include/config.h           eigene Konfiguration (nicht im Repo)
include/web_page.h         Einstellungsseite (HTML/CSS/JS)
docs/webseite.png          Screenshot der Einstellungsseite
src/main.cpp               Firmware
platformio.ini             Board, Bibliotheken, Display-Pins
case.3mf                   Gehäuse (Marius M, CC BY-NC-SA 4.0)
```

## Bibliotheken

- [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) – Display
- [ArduinoJson](https://arduinojson.org/) – JSON-Verarbeitung
- [XPT2046_Touchscreen](https://github.com/PaulStoffregen/XPT2046_Touchscreen) – Touch
- [QRCode](https://github.com/ricmoo/QRCode) – QR-Code

## Lizenz

Der Code (Firmware, Webseite, Konfiguration) steht unter der **MIT-Lizenz**, siehe [`LICENSE`](LICENSE).

Ausgenommen sind:
- **`case.3mf`**: CC BY-NC-SA 4.0, siehe [Gehäuse](#gehäuse)
- **Daten der Wiener Linien**: CC BY 4.0, siehe unten

## Datenquelle & Lizenz der Daten

Datenquelle: **Stadt Wien – data.wien.gv.at / Wiener Linien**, Lizenz [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/deed.de).
Dokumentation der Schnittstelle: [Wiener Linien Echtzeitdaten (PDF)](https://www.wienerlinien.at/ogd_realtime/doku/ogd/wienerlinien-echtzeitdaten-dokumentation.pdf)

Dies ist ein privates Projekt und steht in keiner Verbindung zu den Wiener Linien.
