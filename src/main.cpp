// ÖffiMonitor – Echtzeit-Abfahrten der Wiener Linien auf dem ESP32-2432S028
// Datenquelle: Wiener Linien – data.gv.at (CC BY 4.0)
//
// Bedienung: Display 3 Sekunden gedrückt halten -> QR-Code zur Einstellungsseite.
//            Kurz tippen schließt den QR-Code wieder.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <time.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <XPT2046_Touchscreen.h>
#include <qrcode.h>

#include "config.h"
#include "web_page.h"

// ---------------------------------------------------------------- Layout
static constexpr int SCREEN_W = 320;
static constexpr int SCREEN_H = 240;
static constexpr int HEADER_H = 32;
static constexpr int ROW_H = 26;
static constexpr int ROWS_PER_PAGE = (SCREEN_H - HEADER_H) / ROW_H;  // 8
static constexpr uint32_t PAGE_MS = 8000;
static constexpr int MAX_ROWS = 24;

static constexpr uint32_t LONG_PRESS_MS = 3000;
#ifndef QR_SECONDS
#define QR_SECONDS 5
#endif
static constexpr uint32_t QR_SHOW_MS = QR_SECONDS * 1000UL;
static constexpr uint32_t RELEASE_DEBOUNCE_MS = 200;  // Touch gilt erst nach 200 ms ohne Kontakt als losgelassen
static constexpr const char *HOSTNAME = "oeffimonitor";

// Touch (XPT2046) hängt am CYD an einem eigenen SPI-Bus
static constexpr int TOUCH_CLK = 25, TOUCH_MISO = 39, TOUCH_MOSI = 32, TOUCH_CS = 33, TOUCH_IRQ = 36;

static TFT_eSPI tft;
static TFT_eSprite rowSpr(&tft);
static TFT_eSprite hdrSpr(&tft);
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen touch(TOUCH_CS, TOUCH_IRQ);
static WebServer server(80);
static Preferences prefs;

// ---------------------------------------------------------------- Daten
struct Row {
    char line[8];
    char towards[64];  // UTF-8
    char type[16];
    int cd[2];  // Countdown in Minuten, -1 = keine
};

static Row rows[MAX_ROWS];
static int rowCount = 0;
static char stationTitle[64] = "...";  // UTF-8
static bool lastFetchOk = false;
static bool haveData = false;
static char errorText[64] = "";

static uint32_t lastFetch = 0;
static uint32_t lastPageSwitch = 0;
static int page = 0;
static int lastMinuteDrawn = -1;

// Einstellungen (im NVS gespeichert, Standard aus config.h)
static char cfgQuery[32] = STOP_QUERY;  // z.B. "diva=60201320"
static char cfgLines[128] = "";         // "U1,U3" – leer = alle Linien
static bool reloadRequested = false;

// Display-Einstellungen (über die Webseite änderbar)
#ifndef DEFAULT_BRIGHTNESS
#define DEFAULT_BRIGHTNESS 200
#endif
static constexpr uint8_t MIN_BRIGHTNESS = 5;  // ganz aus wäre verwirrend
static constexpr int BL_PWM_CHANNEL = 0;
static constexpr uint32_t DEFAULT_U_COLORS[6] = {COLOR_U1, COLOR_U2, COLOR_U3,
                                                 COLOR_U4, COLOR_U5, COLOR_U6};
static uint8_t cfgBrightness = DEFAULT_BRIGHTNESS;  // 5..255
static uint32_t cfgUColor[6] = {COLOR_U1, COLOR_U2, COLOR_U3, COLOR_U4, COLOR_U5, COLOR_U6};
static bool redrawRequested = false;

// QR-/Einstellungsmodus
static bool qrMode = false;
static uint32_t qrSince = 0;
static uint32_t touchStart = 0;
static uint32_t lastTouchSeen = 0;
static bool touchHandled = false;
static bool progressShown = false;

// UTF-8 -> ASCII, damit die eingebauten Fonts Umlaute darstellen können
static void toAscii(const char *in, char *out, const size_t outLen) {
    size_t o = 0;
    auto put = [&](const char *s) {
        while (*s && o + 1 < outLen) out[o++] = *s++;
    };
    for (auto p = reinterpret_cast<const uint8_t *>(in); *p && o + 1 < outLen; ++p) {
        if (*p < 0x80) {
            out[o++] = static_cast<char>(*p);
        } else if (*p == 0xC3 && p[1]) {
            switch (p[1]) {
                case 0xA4: put("ae"); break;
                case 0xB6: put("oe"); break;
                case 0xBC: put("ue"); break;
                case 0x84: put("Ae"); break;
                case 0x96: put("Oe"); break;
                case 0x9C: put("Ue"); break;
                case 0x9F: put("ss"); break;
                case 0xA9: case 0xA8: put("e"); break;
                default: break;
            }
            ++p;
        }
        // andere Multibyte-Zeichen werden verworfen
    }
    out[o] = '\0';
    // trailing Leerzeichen entfernen
    while (o > 0 && out[o - 1] == ' ') out[--o] = '\0';
}

// UTF-8 kopieren und Leerzeichen am Ende entfernen
static void copyTrim(const char *in, char *out, const size_t outLen) {
    strlcpy(out, in, outLen);
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
}

// ---------------------------------------------------------------- Farben
static uint16_t hexColor(const uint32_t rgb) {
    return tft.color565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

static uint16_t lineColor(const Row &r) {
    const char *l = r.line;
    if (l[0] == 'U' && l[1] >= '1' && l[1] <= '6' && l[2] == '\0') {
        return hexColor(cfgUColor[l[1] - '1']);
    }
    if (strcmp(l, "WLB") == 0 || strstr(r.type, "WLB")) return hexColor(COLOR_WLB);
    if (strcmp(r.type, "ptMetro") == 0) return hexColor(COLOR_UBAHN);
    if (strncmp(r.type, "ptTram", 6) == 0) return hexColor(COLOR_TRAM);
    if (strcmp(r.type, "ptBusNight") == 0) return hexColor(COLOR_NIGHTBUS);
    if (strncmp(r.type, "ptBus", 5) == 0) return hexColor(COLOR_BUS);
    if (strncmp(r.type, "ptTrain", 7) == 0) return hexColor(COLOR_SBAHN);
    return TFT_DARKGREY;
}

// ---------------------------------------------------------------- Zeichnen
static String fitText(TFT_eSprite &spr, const char *utf8, const int maxW, const uint8_t font) {
    char ascii[64];
    toAscii(utf8, ascii, sizeof(ascii));
    String str(ascii);
    if (spr.textWidth(str, font) <= maxW) return str;
    while (str.length() > 0 && spr.textWidth(str + "..", font) > maxW)
        str.remove(str.length() - 1);
    return str + "..";
}

static void drawHeader() {
    const uint16_t bg = tft.color565(30, 30, 30);
    hdrSpr.fillSprite(bg);

    char clock[6] = "--:--";
    struct tm t;
    if (getLocalTime(&t, 0)) snprintf(clock, sizeof(clock), "%02d:%02d", t.tm_hour, t.tm_min);

    hdrSpr.setTextColor(TFT_WHITE, bg);
    hdrSpr.setTextDatum(MR_DATUM);
    hdrSpr.drawString(clock, SCREEN_W - 6, HEADER_H / 2, 4);
    const int clockW = hdrSpr.textWidth(clock, 4);

    // Status-Punkt: grün = letzte Abfrage ok, rot = Fehler
    hdrSpr.fillCircle(SCREEN_W - 14 - clockW, HEADER_H / 2, 4,
                      lastFetchOk ? TFT_GREEN : TFT_RED);

    const int maxW = SCREEN_W - 30 - clockW - 12;
    hdrSpr.setTextDatum(ML_DATUM);
    hdrSpr.setTextColor(tft.color565(255, 200, 0), bg);
    hdrSpr.drawString(fitText(hdrSpr, qrMode ? "Einstellungen" : stationTitle, maxW, 4),
                      6, HEADER_H / 2, 4);

    hdrSpr.drawFastHLine(0, HEADER_H - 1, SCREEN_W, tft.color565(255, 200, 0));
    hdrSpr.pushSprite(0, 0);
}

static void drawRow(const int screenIdx, const Row *r) {
    const uint16_t bg = (screenIdx % 2) ? tft.color565(18, 18, 18) : TFT_BLACK;
    rowSpr.fillSprite(bg);

    if (r) {
        // Linien-Badge
        const uint16_t c = lineColor(*r);
        rowSpr.fillRoundRect(4, 3, 44, ROW_H - 6, 4, c);
        rowSpr.setTextColor(TFT_WHITE, c);
        rowSpr.setTextDatum(MC_DATUM);
        rowSpr.drawString(r->line, 26, ROW_H / 2, 2);

        // zweite Abfahrt (klein, grau) und erste Abfahrt (groß)
        char buf[8];
        int right = SCREEN_W - 4;
        rowSpr.setTextDatum(MR_DATUM);
        if (r->cd[1] >= 0) {
            snprintf(buf, sizeof(buf), "%d", r->cd[1]);
            rowSpr.setTextColor(TFT_LIGHTGREY, bg);
            rowSpr.drawString(buf, right, ROW_H / 2, 2);
        }
        right -= 26;
        if (r->cd[0] == 0) strcpy(buf, "*");
        else snprintf(buf, sizeof(buf), "%d", r->cd[0]);
        rowSpr.setTextColor(r->cd[0] <= 1 ? tft.color565(255, 200, 0) : TFT_WHITE, bg);
        rowSpr.drawString(buf, right, ROW_H / 2, 4);

        // Fahrtziel
        const int maxW = right - 34 - 56;
        rowSpr.setTextDatum(ML_DATUM);
        rowSpr.setTextColor(TFT_WHITE, bg);
        rowSpr.drawString(fitText(rowSpr, r->towards, maxW, 2), 56, ROW_H / 2, 2);
    }
    rowSpr.pushSprite(0, HEADER_H + screenIdx * ROW_H);
}

static void drawMessage(const char *msg, const uint16_t color) {
    tft.fillRect(0, HEADER_H, SCREEN_W, SCREEN_H - HEADER_H, TFT_BLACK);
    tft.setTextColor(color, TFT_BLACK);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(msg, SCREEN_W / 2, HEADER_H + (SCREEN_H - HEADER_H) / 2, 2);
}

static int pageCount() {
    return rowCount == 0 ? 1 : (rowCount + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
}

static void drawRows() {
    if (!haveData) {
        drawMessage(errorText[0] ? errorText : "Lade Abfahrten...", TFT_LIGHTGREY);
        return;
    }
    if (rowCount == 0) {
        drawMessage(cfgLines[0] ? "Keine Abfahrten (Linienfilter aktiv)" : "Keine Abfahrten",
                    TFT_LIGHTGREY);
        return;
    }
    const int start = page * ROWS_PER_PAGE;
    for (int i = 0; i < ROWS_PER_PAGE; ++i) {
        const int idx = start + i;
        drawRow(i, idx < rowCount ? &rows[idx] : nullptr);
    }
}

static void drawQr() {
    tft.fillRect(0, HEADER_H, SCREEN_W, SCREEN_H - HEADER_H, TFT_BLACK);

    if (WiFi.status() != WL_CONNECTED) {
        drawMessage("Kein WLAN - Einstellungen nicht erreichbar", TFT_RED);
        return;
    }

    const String url = "http://" + WiFi.localIP().toString() + "/";
    constexpr int version = 3;  // 29x29 Module, reicht für ~50 Zeichen
    constexpr int scale = 5;
    constexpr int quiet = 8;
    QRCode qr;
    uint8_t qrData[qrcode_getBufferSize(version)];
    qrcode_initText(&qr, qrData, version, ECC_MEDIUM, url.c_str());

    const int size = qr.size * scale + 2 * quiet;
    const int x0 = 8;
    const int y0 = HEADER_H + (SCREEN_H - HEADER_H - size) / 2;
    tft.fillRect(x0, y0, size, size, TFT_WHITE);
    for (int y = 0; y < qr.size; ++y)
        for (int x = 0; x < qr.size; ++x)
            if (qrcode_getModule(&qr, x, y))
                tft.fillRect(x0 + quiet + x * scale, y0 + quiet + y * scale, scale, scale, TFT_BLACK);

    const int tx = x0 + size + 10;
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Mit dem Handy", tx, y0 + 4, 2);
    tft.drawString("scannen oder", tx, y0 + 22, 2);
    tft.drawString("im Browser:", tx, y0 + 40, 2);
    tft.setTextColor(tft.color565(255, 200, 0), TFT_BLACK);
    tft.drawString(WiFi.localIP().toString(), tx, y0 + 64, 2);
    tft.drawString(String(HOSTNAME) + ".local", tx, y0 + 82, 2);
    tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    tft.drawString(String("schliesst in ") + QR_SECONDS + " s", tx, y0 + size - 18, 2);
}

// `now` ist derselbe Zeitstempel wie in loop(), sonst wird `now - qrSince` negativ (uint32 -> riesig)
static void enterQr(const uint32_t now) {
    qrMode = true;
    qrSince = now;
    drawHeader();
    drawQr();
}

static void leaveQr() {
    qrMode = false;
    qrSince = 0;
    drawHeader();
    drawRows();
}

// ---------------------------------------------------------------- Einstellungen
static void loadSettings() {
    prefs.begin("oeffi", true);
    const String q = prefs.getString("query", STOP_QUERY);
    const String l = prefs.getString("lines", "");
    prefs.end();
    strlcpy(cfgQuery, q.c_str(), sizeof(cfgQuery));
    strlcpy(cfgLines, l.c_str(), sizeof(cfgLines));

    prefs.begin("oeffi", true);
    cfgBrightness = max(MIN_BRIGHTNESS, prefs.getUChar("bright", DEFAULT_BRIGHTNESS));
    for (int i = 0; i < 6; ++i) {
        char key[4] = {'c', 'U', static_cast<char>('1' + i), '\0'};
        cfgUColor[i] = prefs.getULong(key, DEFAULT_U_COLORS[i]) & 0xFFFFFF;
    }
    prefs.end();
    Serial.printf("Einstellungen: %s, Linien: %s, Helligkeit %u\n", cfgQuery,
                  cfgLines[0] ? cfgLines : "alle", cfgBrightness);
}

static void saveSettings() {
    prefs.begin("oeffi", false);
    prefs.putString("query", cfgQuery);
    prefs.putString("lines", cfgLines);
    prefs.end();
}

static void saveDisplaySettings() {
    prefs.begin("oeffi", false);
    prefs.putUChar("bright", cfgBrightness);
    for (int i = 0; i < 6; ++i) {
        char key[4] = {'c', 'U', static_cast<char>('1' + i), '\0'};
        prefs.putULong(key, cfgUColor[i]);
    }
    prefs.end();
}

static void applyBrightness() {
#ifdef TFT_BL
    ledcWrite(BL_PWM_CHANNEL, cfgBrightness);
#endif
}

static bool lineSelected(const char *line) {
    if (!cfgLines[0]) return true;
    const size_t n = strlen(line);
    for (const char *p = cfgLines; (p = strstr(p, line)) != nullptr; p += n) {
        const bool startOk = (p == cfgLines) || p[-1] == ',';
        const bool endOk = p[n] == '\0' || p[n] == ',';
        if (startOk && endOk) return true;
    }
    return false;
}

// ---------------------------------------------------------------- API
// Holt den Monitor für `query` und übernimmt nur die gewählten Linien.
static bool fetchMonitor(const char *query, Row *out, int &count,
                         char *title, const size_t titleLen, char *err, const size_t errLen) {
    count = 0;
    if (WiFi.status() != WL_CONNECTED) {
        strlcpy(err, "Kein WLAN", errLen);
        return false;
    }

    WiFiClientSecure client;
    client.setInsecure();  // kein Zertifikats-Check (einfach, aber ohne Server-Authentifizierung)

    HTTPClient http;
    http.useHTTP10(true);  // kein chunked encoding -> direkt aus dem Stream parsen
    http.setTimeout(10000);
    const String url = String("https://www.wienerlinien.at/ogd_realtime/monitor?") + query;
    if (!http.begin(client, url)) {
        strlcpy(err, "HTTP begin fehlgeschlagen", errLen);
        return false;
    }

    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        snprintf(err, errLen, "HTTP Fehler %d", code);
        http.end();
        return false;
    }

    // Nur die Felder parsen, die wir brauchen (Antwort hat oft > 40 kB)
    JsonDocument filter;
    filter["message"]["messageCode"] = true;
    auto fm = filter["data"]["monitors"][0].to<JsonObject>();
    fm["locationStop"]["properties"]["title"] = true;
    auto fl = fm["lines"][0].to<JsonObject>();
    fl["name"] = true;
    fl["towards"] = true;
    fl["type"] = true;
    fl["departures"]["departure"][0]["departureTime"]["countdown"] = true;

    JsonDocument doc;
    const DeserializationError jerr =
        deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter),
                        DeserializationOption::NestingLimit(20));
    http.end();

    if (jerr) {
        snprintf(err, errLen, "JSON: %s", jerr.c_str());
        return false;
    }
    if ((doc["message"]["messageCode"] | 0) != 1) {
        snprintf(err, errLen, "API Code %d", doc["message"]["messageCode"] | -1);
        return false;
    }

    bool titleSet = false;
    for (JsonObject m : doc["data"]["monitors"].as<JsonArray>()) {
        if (!titleSet) {
            const char *t = m["locationStop"]["properties"]["title"] | "";
            if (*t) {
                copyTrim(t, title, titleLen);
                titleSet = true;
            }
        }
        for (JsonObject l : m["lines"].as<JsonArray>()) {
            if (count >= MAX_ROWS) break;
            Row &r = out[count];
            copyTrim(l["name"] | "?", r.line, sizeof(r.line));
            if (!lineSelected(r.line)) continue;
            copyTrim(l["towards"] | "", r.towards, sizeof(r.towards));
            strlcpy(r.type, l["type"] | "", sizeof(r.type));
            r.cd[0] = r.cd[1] = -1;
            int n = 0;
            for (JsonObject d : l["departures"]["departure"].as<JsonArray>()) {
                const int cd = d["departureTime"]["countdown"] | -1;
                if (cd < 0) continue;
                r.cd[n++] = cd;
                if (n == 2) break;
            }
            if (n > 0) ++count;
        }
    }
    return true;
}

static bool fetchDepartures() {
    int n = 0;
    const bool ok = fetchMonitor(cfgQuery, rows, n, stationTitle, sizeof(stationTitle),
                                 errorText, sizeof(errorText));
    rowCount = n;
    if (!ok) return false;

    // nach nächster Abfahrt sortieren
    std::sort(rows, rows + rowCount, [](const Row &a, const Row &b) { return a.cd[0] < b.cd[0]; });

    errorText[0] = '\0';
    Serial.printf("[%s] %d Zeilen, freier Heap %u\n", stationTitle, rowCount, ESP.getFreeHeap());
    return true;
}

// ---------------------------------------------------------------- Webserver
static bool validDiva(const String &d) {
    if (d.length() < 5 || d.length() > 12) return false;
    for (const char c : d)
        if (!isDigit(c)) return false;
    return true;
}

static bool validLines(const String &l) {
    if (l.length() >= sizeof(cfgLines)) return false;
    for (const char c : l)
        if (!isAlphaNumeric(c) && c != ',' && c != '-' && c != '_') return false;
    return true;
}

static void sendJson(const int code, const JsonDocument &doc) {
    String out;
    serializeJson(doc, out);
    server.send(code, "application/json; charset=utf-8", out);
}

static void handleRoot() {
    server.send_P(200, "text/html; charset=utf-8", WEB_PAGE);
}

// Proxy: reicht eine OGD-CSV-Datei der Wiener Linien unverändert an den Browser durch.
// Nötig, weil wienerlinien.at keine CORS-Header sendet. Ausgewertet wird im Browser.
// Während des Streamens (bis ~1,5 MB) steht die Anzeige kurz still.
static constexpr const char *OGD_FILES[] = {"haltestellen", "haltepunkte", "linien", "fahrwegverlaeufe"};

static void proxyOgd(const char *name) {
    if (WiFi.status() != WL_CONNECTED) {
        server.send(503, "text/plain", "Kein WLAN");
        return;
    }

    WiFiClientSecure upstream;
    upstream.setInsecure();
    HTTPClient http;
    http.useHTTP10(true);  // keine chunked-Antwort vom Upstream, einfach bis Verbindungsende lesen
    http.setTimeout(15000);
    const String url = String("https://www.wienerlinien.at/ogd_realtime/doku/ogd/wienerlinien-ogd-") + name + ".csv";
    if (!http.begin(upstream, url)) {
        server.send(502, "text/plain", "Upstream nicht erreichbar");
        return;
    }
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        server.send(502, "text/plain", String("Upstream HTTP ") + code);
        http.end();
        return;
    }

    WiFiClient *in = http.getStreamPtr();
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);  // chunked an den Browser
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/csv; charset=utf-8", "");

    static uint8_t buf[2048];
    size_t total = 0;
    uint32_t lastData = millis();
    while (server.client().connected() && (in->connected() || in->available())) {
        const int avail = in->available();
        if (avail > 0) {
            const size_t n = in->readBytes(buf, min<size_t>(avail, sizeof(buf)));
            server.sendContent(reinterpret_cast<const char *>(buf), n);
            total += n;
            lastData = millis();
        } else {
            if (millis() - lastData > 15000) break;  // Upstream hängt
            delay(1);
        }
    }
    server.sendContent("");  // Ende der chunked-Antwort
    http.end();
    Serial.printf("OGD %s: %u Bytes weitergereicht\n", name, static_cast<unsigned>(total));
}

static void handleGetConfig() {
    JsonDocument doc;
    doc["query"] = cfgQuery;
    doc["lines"] = cfgLines;
    doc["title"] = stationTitle;
    doc["brightness"] = cfgBrightness;
    JsonObject colors = doc["ucolors"].to<JsonObject>();
    JsonObject defaults = doc["udefaults"].to<JsonObject>();
    for (int i = 0; i < 6; ++i) {
        char key[3] = {'U', static_cast<char>('1' + i), '\0'};
        char hex[8];
        snprintf(hex, sizeof(hex), "#%06lX", static_cast<unsigned long>(cfgUColor[i]));
        colors[key] = hex;
        snprintf(hex, sizeof(hex), "#%06lX", static_cast<unsigned long>(DEFAULT_U_COLORS[i]));
        defaults[key] = hex;
    }
    sendJson(200, doc);
}

// "#RRGGBB" -> 0xRRGGBB, false bei ungültiger Eingabe
static bool parseHexColor(const String &s, uint32_t &out) {
    if (s.length() != 7 || s[0] != '#') return false;
    for (int i = 1; i < 7; ++i)
        if (!isHexadecimalDigit(s[i])) return false;
    out = strtoul(s.c_str() + 1, nullptr, 16);
    return true;
}

// Helligkeit und U-Bahn-Farben. save=0 nur Vorschau (Schieberegler), save=1 dauerhaft speichern.
static void handlePostDisplay() {
    if (server.hasArg("brightness")) {
        const long b = server.arg("brightness").toInt();
        if (b < 0 || b > 255) {
            server.send(400, "text/plain", "Helligkeit muss 0-255 sein");
            return;
        }
        cfgBrightness = max<long>(MIN_BRIGHTNESS, b);
        applyBrightness();
    }

    bool colorsChanged = false;
    for (int i = 0; i < 6; ++i) {
        char key[3] = {'U', static_cast<char>('1' + i), '\0'};
        if (!server.hasArg(key)) continue;
        uint32_t c;
        if (!parseHexColor(server.arg(key), c)) {
            server.send(400, "text/plain", String("Ungueltige Farbe fuer ") + key);
            return;
        }
        cfgUColor[i] = c;
        colorsChanged = true;
    }
    if (colorsChanged) redrawRequested = true;
    if (server.arg("save") == "1") saveDisplaySettings();

    JsonDocument doc;
    doc["ok"] = true;
    sendJson(200, doc);
}

static void handlePostConfig() {
    const String diva = server.arg("diva");
    const String lines = server.arg("lines");
    if (!validDiva(diva)) {
        server.send(400, "text/plain", "Ungueltige DIVA");
        return;
    }
    if (!validLines(lines)) {
        server.send(400, "text/plain", "Ungueltige Linienauswahl");
        return;
    }
    snprintf(cfgQuery, sizeof(cfgQuery), "diva=%s", diva.c_str());
    strlcpy(cfgLines, lines.c_str(), sizeof(cfgLines));
    saveSettings();
    reloadRequested = true;
    Serial.printf("Neue Einstellungen: %s, Linien: %s\n", cfgQuery, cfgLines[0] ? cfgLines : "alle");

    JsonDocument doc;
    doc["ok"] = true;
    sendJson(200, doc);
}

static void setupWebServer() {
    server.on("/", HTTP_GET, handleRoot);
    for (const char *name : OGD_FILES)
        server.on(String("/ogd/") + name + ".csv", HTTP_GET, [name] { proxyOgd(name); });
    server.on("/api/config", HTTP_GET, handleGetConfig);
    server.on("/api/config", HTTP_POST, handlePostConfig);
    server.on("/api/display", HTTP_POST, handlePostDisplay);
    server.onNotFound([] { server.send(404, "text/plain", "Nicht gefunden"); });
    server.begin();

    if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// ---------------------------------------------------------------- Touch
static void handleTouch(const uint32_t now) {
    if (touch.tirqTouched() && touch.touched()) lastTouchSeen = now;
    // Der Touch-Controller liefert beim Halten gelegentlich kurz "nicht gedrückt".
    // Erst nach RELEASE_DEBOUNCE_MS ohne Kontakt zählt es als losgelassen.
    const bool pressed = lastTouchSeen != 0 && now - lastTouchSeen < RELEASE_DEBOUNCE_MS;

    if (pressed) {
        if (touchStart == 0) touchStart = now;
        if (qrMode || touchHandled) return;  // während der QR-Code sichtbar ist, Touch ignorieren
        const uint32_t held = now - touchStart;

        // Fortschrittsbalken unten, damit man sieht, dass das lange Drücken zählt
        if (held > 300) {
            const int w = static_cast<int>(min<uint32_t>(held, LONG_PRESS_MS) * SCREEN_W / LONG_PRESS_MS);
            tft.fillRect(0, SCREEN_H - 4, w, 4, tft.color565(255, 200, 0));
            progressShown = true;
        }
        if (held >= LONG_PRESS_MS) {
            touchHandled = true;  // erst nach dem Loslassen wieder auslösbar
            progressShown = false;
            enterQr(now);
        }
        return;
    }

    if (touchStart != 0) {
        // losgelassen
        if (progressShown && !qrMode) drawRows();  // Balken wieder entfernen
        touchStart = 0;
        touchHandled = false;
        progressShown = false;
    }
}

// ---------------------------------------------------------------- Setup/Loop
void setup() {
    Serial.begin(115200);

    tft.init();
    tft.setRotation(1);  // Querformat
    tft.fillScreen(TFT_BLACK);
#ifdef TFT_BL
    // Hintergrundbeleuchtung per PWM, damit die Helligkeit einstellbar ist
    ledcSetup(BL_PWM_CHANNEL, 5000, 8);
    ledcAttachPin(TFT_BL, BL_PWM_CHANNEL);
    ledcWrite(BL_PWM_CHANNEL, DEFAULT_BRIGHTNESS);
#endif

    touchSpi.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
    touch.begin(touchSpi);
    touch.setRotation(1);

    rowSpr.setColorDepth(16);
    rowSpr.createSprite(SCREEN_W, ROW_H);
    hdrSpr.setColorDepth(16);
    hdrSpr.createSprite(SCREEN_W, HEADER_H);

    loadSettings();
    applyBrightness();

    strlcpy(stationTitle, "ÖffiMonitor", sizeof(stationTitle));
    drawHeader();
    drawMessage("Verbinde mit WLAN...", TFT_LIGHTGREY);

    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) delay(250);

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("WLAN ok, IP %s\n", WiFi.localIP().toString().c_str());
        drawMessage("Lade Abfahrten...", TFT_LIGHTGREY);
    } else {
        drawMessage("WLAN nicht erreichbar - versuche weiter", TFT_RED);
    }

    setupWebServer();
    configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
    lastFetch = millis() - REFRESH_SECONDS * 1000UL;  // sofort abfragen
}

void loop() {
    server.handleClient();
    const uint32_t now = millis();
    handleTouch(now);

    if (reloadRequested) {
        reloadRequested = false;
        haveData = false;
        rowCount = 0;
        page = 0;
        lastFetch = now - REFRESH_SECONDS * 1000UL;
        if (qrMode) {
            leaveQr();
        }
        else drawRows();
    }

    if (redrawRequested) {
        redrawRequested = false;
        if (!qrMode) drawRows();
    }

    if (qrMode && now - qrSince >= QR_SHOW_MS) {
        leaveQr();
    }

    if (now - lastFetch >= REFRESH_SECONDS * 1000UL) {
        lastFetch = now;
        lastFetchOk = fetchDepartures();
        if (lastFetchOk) haveData = true;
        if (page >= pageCount()) page = 0;
        lastPageSwitch = now;
        drawHeader();
        if (!qrMode) drawRows();
    }

    // Blättern, wenn mehr Linien als Platz am Display
    if (!qrMode && touchStart == 0 && haveData && pageCount() > 1 && now - lastPageSwitch >= PAGE_MS) {
        lastPageSwitch = now;
        page = (page + 1) % pageCount();
        drawRows();
    }

    // Uhrzeit jede Minute aktualisieren
    struct tm t;
    if (getLocalTime(&t, 0) && t.tm_min != lastMinuteDrawn) {
        lastMinuteDrawn = t.tm_min;
        drawHeader();
    }

    delay(5);
}
