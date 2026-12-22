#pragma once
// Optional: Kopiere diese Datei nach include/config.h und passe die Werte an.
// Ohne config.h (oder für jede Zeile, die fehlt) gelten die Standardwerte aus src/main.cpp.
// config.h ist in .gitignore, damit dein WLAN-Passwort nicht im Repo landet.

// WLAN vorgeben (optional). Ohne diese Zeilen startet beim ersten Mal ein Hotspot
// zur Einrichtung. Über den Hotspot gespeicherte Daten haben Vorrang.
// #define WIFI_SSID     "DeinWLAN"
// #define WIFI_PASSWORD "DeinPasswort"

// Station: entweder ganze Station per DIVA ("diva=...")
// oder einen einzelnen Bahnsteig per RBL ("stopId=...").
// DIVA-Nummern: https://www.wienerlinien.at/ogd_realtime/doku/ogd/wienerlinien-ogd-haltestellen.csv
#define STOP_QUERY "diva=60201320"   // Stephansplatz

// Abfrageintervall in Sekunden (bitte nicht zu oft, min. 15 s)
#define REFRESH_SECONDS 30

// Kennfarben der U-Bahn-Linien (Hex 0xRRGGBB)
#define COLOR_U1 0xE3000F  // Rot      – Oberlaa – Leopoldau
#define COLOR_U2 0xA862A4  // Violett  – Karlsplatz – Seestadt
#define COLOR_U3 0xEF7C00  // Orange   – Ottakring – Simmering
#define COLOR_U4 0x00963F  // Grün     – Hütteldorf – Heiligenstadt
#define COLOR_U5 0x008F95  // Türkis   – Karlsplatz – Frankhplatz (in Bau, ca. 2030)
#define COLOR_U6 0x9D6830  // Braun    – Siebenhirten – Floridsdorf

// Kennfarben der Verkehrsmittel (Hex 0xRRGGBB)
#define COLOR_SBAHN     0x459BD6  // Hellblau   – S-Bahn
#define COLOR_UBAHN     0x3B87C9  // Hellblau   – U-Bahn allgemein (Linie ohne eigene Farbe)
#define COLOR_WLB       0x23568E  // Dunkelblau – Badner Bahn
#define COLOR_TRAM      0xC00808  // Dunkelrot  – Straßenbahn
#define COLOR_BUS       0x13285A  // Tiefblau   – Buslinien
#define COLOR_NIGHTBUS  0x141E5A  // Nachtbus (N-Linien)

// Standardfarbe des Titels im Kopf, z. B. der Haltestellenname (über die Webseite änderbar)
#define COLOR_TITLE     0xFFC800  // Gelb

// Touch-Kalibrierung (optional): Rohwerte am Bildschirmrand.
// Nur ändern, wenn die Knöpfe am Display nicht dort reagieren, wo sie gezeichnet sind.
// #define TOUCH_X_MIN 200
// #define TOUCH_X_MAX 3700
// #define TOUCH_Y_MIN 240
// #define TOUCH_Y_MAX 3800
