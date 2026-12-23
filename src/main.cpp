// ÖffiMonitor – Echtzeit-Abfahrten der Wiener Linien auf dem ESP32-2432S028
// Datenquelle: Wiener Linien – data.gv.at (CC BY 4.0)
//
// Bedienung: Display 3 Sekunden gedrückt halten -> Einstellungs-Bildschirm mit QR-Code
//            zur Webseite und den Knöpfen "WLAN ändern" und "Zurück".
// Ohne WLAN-Zugangsdaten startet ein Hotspot mit QR-Code zur WLAN-Einrichtung.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <time.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <vector>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <XPT2046_Touchscreen.h>
#include <qrcode.h>

// config.h ist optional: alles, was dort fehlt, bekommt hier einen Standardwert
#if __has_include("config.h")
#include "config.h"
#endif
#ifndef STOP_QUERY
#define STOP_QUERY "diva=60201320"  // Stephansplatz
#endif
#ifndef REFRESH_SECONDS
#define REFRESH_SECONDS 30
#endif
#ifndef COLOR_U1
#define COLOR_U1 0xE3000F
#endif
#ifndef COLOR_U2
#define COLOR_U2 0xA862A4
#endif
#ifndef COLOR_U3
#define COLOR_U3 0xEF7C00
#endif
#ifndef COLOR_U4
#define COLOR_U4 0x00963F
#endif
#ifndef COLOR_U5
#define COLOR_U5 0x008F95
#endif
#ifndef COLOR_U6
#define COLOR_U6 0x9D6830
#endif
#ifndef COLOR_SBAHN
#define COLOR_SBAHN 0x459BD6
#endif
#ifndef COLOR_UBAHN
#define COLOR_UBAHN 0x3B87C9
#endif
#ifndef COLOR_WLB
#define COLOR_WLB 0x23568E
#endif
#ifndef COLOR_TRAM
#define COLOR_TRAM 0xC00808
#endif
#ifndef COLOR_BUS
#define COLOR_BUS 0x13285A
#endif
#ifndef COLOR_NIGHTBUS
#define COLOR_NIGHTBUS 0x141E5A
#endif
#ifndef COLOR_TITLE
#define COLOR_TITLE 0xFFC800  // Titel im Kopf (Haltestellenname)
#endif
#include "web_page.h"
#include "wifi_page.h"

// ---------------------------------------------------------------- Layout
static constexpr int SCREEN_W = 320;
static constexpr int SCREEN_H = 240;
static constexpr int HEADER_H = 32;
static constexpr int ROW_H = 26;
static constexpr int ROWS_PER_PAGE = (SCREEN_H - HEADER_H) / ROW_H;  // 8
static constexpr uint32_t PAGE_MS = 8000;
static constexpr int MAX_ROWS = 24;

static constexpr uint32_t LONG_PRESS_MS = 3000;
static constexpr uint32_t RELEASE_DEBOUNCE_MS = 200;  // Touch gilt erst nach 200 ms ohne Kontakt als losgelassen
static constexpr auto HOSTNAME = "oeffimonitor";

// Touch (XPT2046) hängt am CYD an einem eigenen SPI-Bus
static constexpr int TOUCH_CLK = 25, TOUCH_MISO = 39, TOUCH_MOSI = 32, TOUCH_CS = 33, TOUCH_IRQ = 36;

// Rohwerte des Touch-Controllers am Bildschirmrand (Knöpfe liegen daneben? -> in config.h anpassen)
#ifndef TOUCH_X_MIN
#define TOUCH_X_MIN 200
#endif
#ifndef TOUCH_X_MAX
#define TOUCH_X_MAX 3700
#endif
#ifndef TOUCH_Y_MIN
#define TOUCH_Y_MIN 240
#endif
#ifndef TOUCH_Y_MAX
#define TOUCH_Y_MAX 3800
#endif

// WLAN
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif
static constexpr uint32_t WIFI_ASK_FIRST_MS = 20000;  // ohne Verbindung: so lange warten, bis gefragt wird
static constexpr uint32_t WIFI_ASK_AGAIN_MS = 120000; // nach "Weiter versuchen"
static constexpr uint32_t WIFI_RETRY_MS = 30000;      // Verbindungsversuch wiederholen
static constexpr uint32_t WIFI_TEST_MS = 15000;       // so lange darf das neue WLAN zum Verbinden brauchen
static constexpr uint32_t RESTART_DELAY_MS = 4000;    // nach erfolgreicher Einrichtung

// RGB-LED auf der Rückseite, low-aktiv (LOW = an, HIGH = aus)
static constexpr int LED_R = 4, LED_G = 16, LED_B = 17;

static TFT_eSPI tft;
static TFT_eSprite rowSpr(&tft);
static TFT_eSprite hdrSpr(&tft);
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen touch(TOUCH_CS, TOUCH_IRQ);
static WebServer server(80);
static DNSServer dns;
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
static int lastSecondDrawn = -1;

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
static uint32_t cfgTitleColor = COLOR_TITLE;
static bool redrawRequested = false;

// Bildschirme
enum class Screen { Main, Settings, WifiAsk, Hotspot };
static Screen screen = Screen::Main;

// Touch
static uint32_t touchStart = 0;
static uint32_t lastTouchSeen = 0;
static bool touchHandled = false;
static bool progressShown = false;
static int touchX = 0, touchY = 0;  // Position beim Aufsetzen

struct Button {
    int x, y, w, h;
    const char *label;
};
static constexpr Button BTN_SET_WIFI{178, 142, 136, 38, "WLAN ändern"};
static constexpr Button BTN_SET_BACK{178, 188, 136, 38, "Zurück"};
static constexpr Button BTN_ASK_NEW{10, 164, 145, 44, "Neues WLAN"};
static constexpr Button BTN_ASK_RETRY{165, 164, 145, 44, "Weiter versuchen"};
static constexpr Button BTN_HS_CANCEL{196, 198, 118, 34, "Abbrechen"};

// WLAN-Zugangsdaten (NVS, sonst aus config.h)
static char wifiSsid[33] = "";
static char wifiPass[65] = "";
static bool wasConnected = false;
static uint32_t offlineSince = 0;
static uint32_t lastWifiRetry = 0;
static uint32_t askDelay = WIFI_ASK_FIRST_MS;

// Hotspot zur WLAN-Einrichtung
static bool hotspotActive = false;
static bool hotspotCanCancel = false;  // es gibt ein altes WLAN, zu dem man zurück kann
static bool hotspotKeepSta = false;    // beim Start war das alte WLAN verbunden
static char apSsid[24] = "";
static char apPass[12] = "";
static int hotspotPhase = -1;  // 0 = kein Handy verbunden, 1 = Handy im Hotspot
enum class WifiTest { Idle, Pending, Testing, Ok, Fail };
static WifiTest wifiTest = WifiTest::Idle;
static uint32_t wifiTestSince = 0;
static char testSsid[33] = "";
static char testPass[65] = "";

// Die eingebauten Fonts kennen nur ASCII: ä/ö/ü werden als a/o/u abgelegt (mark = 1)
// und die Punkte beim Zeichnen selbst ergänzt
struct GlyphText {
    char s[72];
    uint8_t mark[72];
    size_t len;
};

static void toGlyphs(const char *in, GlyphText &g, const uint8_t font) {
    g.len = 0;
    auto put = [&](const char c, const uint8_t m = 0) {
        if (g.len + 3 < sizeof(g.s)) {  // Platz für ".." beim Kürzen
            g.s[g.len] = c;
            g.mark[g.len++] = m;
        }
    };
    for (auto p = reinterpret_cast<const uint8_t *>(in); *p; ++p) {
        if (*p < 0x80) {
            put(static_cast<char>(*p));
            continue;
        }
        if (*p == 0xC3 && p[1]) {
            const uint8_t c = *++p;
            char base = 0;
            switch (c) {
                case 0xA4: base = 'a'; break;
                case 0xB6: base = 'o'; break;
                case 0xBC: base = 'u'; break;
                case 0x84: base = 'A'; break;
                case 0x96: base = 'O'; break;
                case 0x9C: base = 'U'; break;
                default: break;
            }
            if (base && font == 4 && isupper(base)) {
                // über Großbuchstaben ist in Font 4 kein Platz
                put(base);
                put('e');
            } else if (base) {
                put(base, 1);
            } else if (c == 0x9F) {
                put('s');
                put('s');
            } else if (c == 0xA9 || c == 0xA8) {
                put('e');
            }
            continue;
        }
        // andere Multibyte-Zeichen werden verworfen
        while ((p[1] & 0xC0) == 0x80) ++p;
    }
    while (g.len > 0 && g.s[g.len - 1] == ' ') --g.len;
    g.s[g.len] = '\0';
}

// Umlautpunkte, abgestimmt auf die Glyphen von Font 2 (16 px) und Font 4 (26 px)
static void drawUmlautDots(TFT_eSPI &gfx, const char base, const int x, const int top,
                           const uint8_t font, const uint32_t color) {
    if (font == 2) {
        const int y = top + (isupper(base) ? 1 : 4);
        const int dx = (base == 'a' || base == 'u') ? 4 : 5;
        gfx.drawPixel(x + 1, y, color);
        gfx.drawPixel(x + dx, y, color);
    } else if (font == 4 && !isupper(base)) {
        const int dx1 = base == 'o' ? 4 : 3;
        const int dx2 = base == 'a' ? 8 : base == 'o' ? 9 : 10;
        gfx.fillRect(x + dx1, top + 3, 2, 2, color);
        gfx.fillRect(x + dx2, top + 3, 2, 2, color);
    }
}

// UTF-8-Text mit Umlauten zeichnen (Datum wie bei drawString), optional mit ".." auf maxW gekürzt
static void drawUtf8(TFT_eSPI &gfx, const char *utf8, const int x, const int y, const uint8_t font,
                     const int maxW = 0) {
    GlyphText g;
    toGlyphs(utf8, g, font);
    if (maxW > 0 && gfx.textWidth(g.s, font) > maxW) {
        const int ell = gfx.textWidth("..", font);
        while (g.len > 0) {
            g.s[g.len] = '\0';
            if (gfx.textWidth(g.s, font) + ell <= maxW) break;
            --g.len;
        }
        g.s[g.len] = g.s[g.len + 1] = '.';
        g.mark[g.len] = g.mark[g.len + 1] = 0;
        g.len += 2;
        g.s[g.len] = '\0';
    }
    gfx.drawString(g.s, x, y, font);

    const uint8_t datum = gfx.getTextDatum();
    if (datum > BR_DATUM) return;  // Baseline-Datums brauchen wir nicht
    const int left = x - (datum % 3) * gfx.textWidth(g.s, font) / 2;
    const int top = y - (datum / 3) * gfx.fontHeight(font) / 2;
    int cx = left;
    for (size_t i = 0; i < g.len; ++i) {
        const char one[2] = {g.s[i], '\0'};
        if (g.mark[i]) drawUmlautDots(gfx, g.s[i], cx, top, font, gfx.textcolor);
        cx += gfx.textWidth(one, font);
    }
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

static void drawHeader() {
    const uint16_t bg = tft.color565(30, 30, 30);
    hdrSpr.fillSprite(bg);

    char hh[3] = "--", mm[3] = "--";
    bool colonOn = true;
    struct tm t;
    if (getLocalTime(&t, 0)) {
        snprintf(hh, sizeof(hh), "%02d", t.tm_hour);
        snprintf(mm, sizeof(mm), "%02d", t.tm_min);
        colonOn = t.tm_sec % 2 == 0;  // Doppelpunkt blinkt im Sekundentakt
    }

    // Stunden, Doppelpunkt und Minuten einzeln zeichnen: der unsichtbare Doppelpunkt
    // behält seine Breite, damit die Uhr beim Blinken nicht hin und her springt
    const int wMin = hdrSpr.textWidth(mm, 4);
    const int wColon = hdrSpr.textWidth(":", 4);
    const int wHour = hdrSpr.textWidth(hh, 4);
    const int clockW = wHour + wColon + wMin;
    const int right = SCREEN_W - 6;
    hdrSpr.setTextDatum(MR_DATUM);
    hdrSpr.setTextColor(TFT_WHITE, bg);
    hdrSpr.drawString(mm, right, HEADER_H / 2, 4);
    hdrSpr.drawString(hh, right - wMin - wColon, HEADER_H / 2, 4);
    if (colonOn) hdrSpr.drawString(":", right - wMin, HEADER_H / 2, 4);

    // Status-Punkt: grün = letzte Abfrage ok, rot = Fehler
    hdrSpr.fillCircle(SCREEN_W - 14 - clockW, HEADER_H / 2, 4,
                      lastFetchOk ? TFT_GREEN : TFT_RED);

    const int maxW = SCREEN_W - 30 - clockW - 12;
    hdrSpr.setTextDatum(ML_DATUM);
    hdrSpr.setTextColor(hexColor(cfgTitleColor), bg);
    const char *title = screen == Screen::Settings ? "Einstellungen"
                      : screen == Screen::Hotspot  ? "WLAN einrichten"
                      : screen == Screen::WifiAsk  ? "Kein WLAN"
                                                   : stationTitle;
    drawUtf8(hdrSpr, title, 6, HEADER_H / 2, 4, maxW);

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
        drawUtf8(rowSpr, r->towards, 56, ROW_H / 2, 2, maxW);
    }
    rowSpr.pushSprite(0, HEADER_H + screenIdx * ROW_H);
}

static void clearBody() {
    tft.fillRect(0, HEADER_H, SCREEN_W, SCREEN_H - HEADER_H, TFT_BLACK);
}

static void drawMessage(const char *msg, const uint16_t color) {
    clearBody();
    tft.setTextColor(color, TFT_BLACK);
    tft.setTextDatum(MC_DATUM);
    drawUtf8(tft, msg, SCREEN_W / 2, HEADER_H + (SCREEN_H - HEADER_H) / 2, 2);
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

static void saveWifi();

// Zeichnet einen QR-Code mit weißem Rand, gibt die Kantenlänge in Pixeln zurück
static int drawQrCode(const char *text, const uint8_t version, const int x0, const int y0, const int scale) {
    constexpr int quiet = 8;
    QRCode qr;
    uint8_t qrData[qrcode_getBufferSize(version)];
    qrcode_initText(&qr, qrData, version, ECC_LOW, text);

    const int size = qr.size * scale + 2 * quiet;
    tft.fillRect(x0, y0, size, size, TFT_WHITE);
    for (int y = 0; y < qr.size; ++y)
        for (int x = 0; x < qr.size; ++x)
            if (qrcode_getModule(&qr, x, y))
                tft.fillRect(x0 + quiet + x * scale, y0 + quiet + y * scale, scale, scale, TFT_BLACK);
    return size;
}

static void drawButton(const Button &b, const bool primary) {
    const uint16_t bg = primary ? tft.color565(255, 200, 0) : tft.color565(60, 60, 60);
    tft.fillRoundRect(b.x, b.y, b.w, b.h, 6, bg);
    tft.setTextColor(primary ? TFT_BLACK : TFT_WHITE, bg);
    tft.setTextDatum(MC_DATUM);
    drawUtf8(tft, b.label, b.x + b.w / 2, b.y + b.h / 2, 2);
}

static bool hit(const Button &b, const int x, const int y) {
    constexpr int slack = 6;  // Touch ist nicht pixelgenau
    return x >= b.x - slack && x < b.x + b.w + slack && y >= b.y - slack && y < b.y + b.h + slack;
}

static void drawText(const char *text, const int x, const int y, const uint16_t color) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(color, TFT_BLACK);
    drawUtf8(tft, text, x, y, 2);
}

static void drawCentered(const char *text, const int y, const uint16_t color, const uint8_t font = 2) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(color, TFT_BLACK);
    drawUtf8(tft, text, SCREEN_W / 2, y, font);
}

// Bildschirm nach 3 s Drücken: QR-Code zur Einstellungsseite, "WLAN ändern", "Zurück"
static void drawSettings() {
    clearBody();
    if (WiFi.status() == WL_CONNECTED) {
        const String url = "http://" + WiFi.localIP().toString() + "/";
        drawQrCode(url.c_str(), 3, 8, HEADER_H + 23, 5);  // 29 Module -> 161 px

        constexpr int tx = 178;
        drawText("Mit dem Handy", tx, HEADER_H + 14, TFT_WHITE);
        drawText("scannen oder", tx, HEADER_H + 30, TFT_WHITE);
        drawText("im Browser:", tx, HEADER_H + 46, TFT_WHITE);
        drawText(WiFi.localIP().toString().c_str(), tx, HEADER_H + 68, tft.color565(255, 200, 0));
        drawText((String(HOSTNAME) + ".local").c_str(), tx, HEADER_H + 84, tft.color565(255, 200, 0));
    } else {
        drawText("Kein WLAN -", 12, HEADER_H + 40, TFT_RED);
        drawText("Einstellungsseite", 12, HEADER_H + 60, TFT_RED);
        drawText("nicht erreichbar", 12, HEADER_H + 80, TFT_RED);
    }
    drawButton(BTN_SET_WIFI, false);
    drawButton(BTN_SET_BACK, true);
}

// Frage, wenn das gespeicherte WLAN nicht erreichbar ist
static void drawWifiAsk() {
    clearBody();
    const String line = String("WLAN \"") + wifiSsid + "\"";
    drawCentered(line.c_str(), HEADER_H + 34, TFT_WHITE);
    drawCentered("ist nicht erreichbar.", HEADER_H + 54, TFT_WHITE);
    drawCentered("Neues WLAN einrichten oder", HEADER_H + 88, TFT_LIGHTGREY);
    drawCentered("weiter versuchen?", HEADER_H + 106, TFT_LIGHTGREY);
    drawButton(BTN_ASK_NEW, false);
    drawButton(BTN_ASK_RETRY, true);
}

// Hotspot: erst QR-Code zum Verbinden mit dem Hotspot, dann QR-Code zur Einrichtungsseite
static void drawHotspot() {
    clearBody();
    const uint16_t yellow = tft.color565(255, 200, 0);
    const String apIp = WiFi.softAPIP().toString();
    char qrText[80];
    if (hotspotPhase == 1) snprintf(qrText, sizeof(qrText), "http://%s/", apIp.c_str());
    else snprintf(qrText, sizeof(qrText), "WIFI:T:WPA;S:%s;P:%s;;", apSsid, apPass);
    drawQrCode(qrText, 4, 6, HEADER_H + 13, 5);  // 33 Module -> 181 px

    constexpr int tx = 195;
    if (hotspotPhase == 1) {
        drawText("2. Seite öffnet", tx, HEADER_H + 14, TFT_WHITE);
        drawText("sich von selbst.", tx, HEADER_H + 30, TFT_WHITE);
        drawText("Sonst QR scannen", tx, HEADER_H + 54, TFT_LIGHTGREY);
        drawText("oder öffnen:", tx, HEADER_H + 70, TFT_LIGHTGREY);
        drawText(apIp.c_str(), tx, HEADER_H + 86, yellow);
    } else {
        drawText("1. QR scannen", tx, HEADER_H + 14, TFT_WHITE);
        drawText("oder WLAN:", tx, HEADER_H + 38, TFT_LIGHTGREY);
        drawText(apSsid, tx, HEADER_H + 54, yellow);
        drawText("Passwort:", tx, HEADER_H + 74, TFT_LIGHTGREY);
        drawText(apPass, tx, HEADER_H + 90, yellow);
    }

    if (wifiTest == WifiTest::Pending || wifiTest == WifiTest::Testing)
        drawText("Verbinde...", tx, HEADER_H + 122, yellow);
    else if (wifiTest == WifiTest::Fail)
        drawText("Fehlgeschlagen", tx, HEADER_H + 122, TFT_RED);

    if (hotspotCanCancel) drawButton(BTN_HS_CANCEL, false);
}

static void drawWifiOk() {
    clearBody();
    drawCentered("Verbunden mit", HEADER_H + 50, TFT_GREEN);
    drawCentered(wifiSsid, HEADER_H + 78, TFT_WHITE, 4);
    drawCentered(("IP " + WiFi.localIP().toString()).c_str(), HEADER_H + 110, TFT_LIGHTGREY);
    drawCentered("Starte neu...", HEADER_H + 140, TFT_LIGHTGREY);
}

static void showScreen(const Screen s) {
    screen = s;
    drawHeader();
    switch (s) {
        case Screen::Main: drawRows(); break;
        case Screen::Settings: drawSettings(); break;
        case Screen::WifiAsk: drawWifiAsk(); break;
        case Screen::Hotspot:
            if (wifiTest == WifiTest::Ok) drawWifiOk();
            else drawHotspot();
            break;
    }
}

// ---------------------------------------------------------------- Hotspot
static void startHotspot() {
    hotspotCanCancel = wifiSsid[0] != '\0';
    hotspotKeepSta = WiFi.status() == WL_CONNECTED;
    // Läuft kein Verbindungsversuch, bleibt der Funkkanal ruhig und das Handy fliegt nicht raus
    if (!hotspotKeepSta) WiFi.disconnect();

    const uint64_t mac = ESP.getEfuseMac();
    snprintf(apSsid, sizeof(apSsid), "OeffiMonitor-%02X%02X",
             static_cast<unsigned>((mac >> 32) & 0xFF), static_cast<unsigned>((mac >> 40) & 0xFF));
    // ohne leicht verwechselbare Zeichen (0/O, 1/l/I), damit man es auch abtippen kann
    static constexpr char chars[] = "abcdefghjkmnpqrstuvwxyz23456789";
    for (int i = 0; i < 10; ++i) apPass[i] = chars[esp_random() % (sizeof(chars) - 1)];
    apPass[10] = '\0';

    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(apSsid, apPass);
    dns.start(53, "*", WiFi.softAPIP());
    WiFi.scanNetworks(true);  // Liste für die Einrichtungsseite schon vorbereiten

    hotspotActive = true;
    hotspotPhase = 0;
    wifiTest = WifiTest::Idle;
    Serial.printf("Hotspot %s gestartet, IP %s\n", apSsid, WiFi.softAPIP().toString().c_str());
    showScreen(Screen::Hotspot);
}

static void stopHotspot() {
    dns.stop();
    WiFi.scanDelete();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    hotspotActive = false;
    wifiTest = WifiTest::Idle;
    if (WiFi.status() != WL_CONNECTED && wifiSsid[0]) WiFi.begin(wifiSsid, wifiPass);
    offlineSince = millis();
    lastWifiRetry = millis();
    askDelay = WIFI_ASK_AGAIN_MS;
    showScreen(Screen::Main);
}

static void hotspotLoop(const uint32_t now) {
    dns.processNextRequest();

    const int phase = WiFi.softAPgetStationNum() > 0 ? 1 : 0;
    if (phase != hotspotPhase) {
        hotspotPhase = phase;
        if (screen == Screen::Hotspot && wifiTest != WifiTest::Ok) drawHotspot();
    }

    switch (wifiTest) {
        case WifiTest::Pending:
            // erst vom alten WLAN trennen, sonst wird dessen Verbindung als Erfolg gewertet
            if (WiFi.status() == WL_CONNECTED && now - wifiTestSince < 3000) {
                WiFi.disconnect();
                break;
            }
            Serial.printf("Teste WLAN %s\n", testSsid);
            WiFi.begin(testSsid, testPass);
            wifiTest = WifiTest::Testing;
            wifiTestSince = now;
            break;
        case WifiTest::Testing:
            if (now - wifiTestSince > 500 && WiFi.status() == WL_CONNECTED && WiFi.SSID() == testSsid) {
                strlcpy(wifiSsid, testSsid, sizeof(wifiSsid));
                strlcpy(wifiPass, testPass, sizeof(wifiPass));
                saveWifi();
                wifiTest = WifiTest::Ok;
                wifiTestSince = now;
                Serial.printf("WLAN %s ok, IP %s - Neustart\n", wifiSsid, WiFi.localIP().toString().c_str());
                showScreen(Screen::Hotspot);
            } else if (now - wifiTestSince >= WIFI_TEST_MS) {
                wifiTest = WifiTest::Fail;
                Serial.printf("WLAN %s fehlgeschlagen\n", testSsid);
                if (hotspotKeepSta) WiFi.begin(wifiSsid, wifiPass);
                else WiFi.disconnect();
                showScreen(Screen::Hotspot);
            }
            break;
        case WifiTest::Ok:
            // kurz warten, damit das Handy das Ergebnis noch abholen kann
            if (now - wifiTestSince >= RESTART_DELAY_MS) ESP.restart();
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------- Einstellungen
static void loadSettings() {
    prefs.begin("oeffi", true);
    const String q = prefs.getString("query", STOP_QUERY);
    const String l = prefs.getString("lines", "");
    const String name = prefs.isKey("name") ? prefs.getString("name", "") : String();
    prefs.end();
    strlcpy(cfgQuery, q.c_str(), sizeof(cfgQuery));
    strlcpy(cfgLines, l.c_str(), sizeof(cfgLines));
    // gespeicherter Name, bis die API einen liefert (z.B. wenn gerade nichts fährt)
    strlcpy(stationTitle, name.length() ? name.c_str() : "ÖffiMonitor", sizeof(stationTitle));

    // WLAN: über den Hotspot gespeicherte Daten haben Vorrang vor config.h
    prefs.begin("oeffi", true);
    const String ws = prefs.isKey("wssid") ? prefs.getString("wssid", "") : String();
    const String wp = prefs.isKey("wpass") ? prefs.getString("wpass", "") : String();
    prefs.end();
    strlcpy(wifiSsid, ws.length() ? ws.c_str() : WIFI_SSID, sizeof(wifiSsid));
    strlcpy(wifiPass, ws.length() ? wp.c_str() : WIFI_PASSWORD, sizeof(wifiPass));

    prefs.begin("oeffi", true);
    cfgBrightness = max(MIN_BRIGHTNESS, prefs.getUChar("bright", DEFAULT_BRIGHTNESS));
    for (int i = 0; i < 6; ++i) {
        char key[4] = {'c', 'U', static_cast<char>('1' + i), '\0'};
        cfgUColor[i] = prefs.getULong(key, DEFAULT_U_COLORS[i]) & 0xFFFFFF;
    }
    cfgTitleColor = prefs.getULong("cTitle", COLOR_TITLE) & 0xFFFFFF;
    prefs.end();
    Serial.printf("Einstellungen: %s, Linien: %s, Helligkeit %u\n", cfgQuery,
                  cfgLines[0] ? cfgLines : "alle", cfgBrightness);
}

static void saveSettings() {
    prefs.begin("oeffi", false);
    prefs.putString("query", cfgQuery);
    prefs.putString("lines", cfgLines);
    prefs.putString("name", stationTitle);
    prefs.end();
}

static void saveWifi() {
    prefs.begin("oeffi", false);
    prefs.putString("wssid", wifiSsid);
    prefs.putString("wpass", wifiPass);
    prefs.end();
}

static void saveDisplaySettings() {
    prefs.begin("oeffi", false);
    prefs.putUChar("bright", cfgBrightness);
    for (int i = 0; i < 6; ++i) {
        char key[4] = {'c', 'U', static_cast<char>('1' + i), '\0'};
        prefs.putULong(key, cfgUColor[i]);
    }
    prefs.putULong("cTitle", cfgTitleColor);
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

// Anfrage kommt von einem Handy im Hotspot (nicht aus dem Heim-WLAN)
static bool fromAp() {
    return hotspotActive && server.client().localIP() == WiFi.softAPIP();
}

static void handleRoot() {
    server.send_P(200, "text/html; charset=utf-8", fromAp() ? WIFI_PAGE : WEB_PAGE);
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
    char hex[8];
    snprintf(hex, sizeof(hex), "#%06lX", static_cast<unsigned long>(cfgTitleColor));
    doc["titleColor"] = hex;
    snprintf(hex, sizeof(hex), "#%06lX", static_cast<unsigned long>(COLOR_TITLE));
    doc["titleDefault"] = hex;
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

// Helligkeit, U-Bahn-Farben und Titelfarbe. save=0 nur Vorschau (Schieberegler), save=1 dauerhaft speichern.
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
    if (server.hasArg("title")) {
        uint32_t c;
        if (!parseHexColor(server.arg("title"), c)) {
            server.send(400, "text/plain", "Ungueltige Titelfarbe");
            return;
        }
        cfgTitleColor = c;
        drawHeader();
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
    // Titel sofort umstellen: gibt es an der neuen Station keine Abfahrten,
    // liefert die API keinen Monitor und damit auch keinen Namen
    const String name = server.arg("name");
    if (name.length()) copyTrim(name.c_str(), stationTitle, sizeof(stationTitle));
    else strlcpy(stationTitle, "...", sizeof(stationTitle));
    saveSettings();
    reloadRequested = true;
    Serial.printf("Neue Einstellungen: %s, Linien: %s\n", cfgQuery, cfgLines[0] ? cfgLines : "alle");

    JsonDocument doc;
    doc["ok"] = true;
    sendJson(200, doc);
}

// --- WLAN-Einrichtung (nur für Handys im Hotspot)
static void handleScan() {
    if (!fromAp()) {
        server.send(403, "text/plain", "Nur im Hotspot");
        return;
    }
    if (server.hasArg("neu")) WiFi.scanDelete();

    JsonDocument doc;
    const int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
        doc["scanning"] = true;
    } else if (n < 0) {
        WiFi.scanNetworks(true);  // noch keine Ergebnisse -> Suche starten
        doc["scanning"] = true;
    } else {
        // stärkstes Signal zuerst, jedes Netz nur einmal
        std::vector<int> idx(n);
        for (int i = 0; i < n; ++i) idx[i] = i;
        std::sort(idx.begin(), idx.end(), [](const int a, const int b) { return WiFi.RSSI(a) > WiFi.RSSI(b); });
        JsonArray nets = doc["networks"].to<JsonArray>();
        std::vector<String> seen;
        for (const int i : idx) {
            const String ssid = WiFi.SSID(i);
            if (ssid.isEmpty() || std::find(seen.begin(), seen.end(), ssid) != seen.end()) continue;
            seen.push_back(ssid);
            JsonObject o = nets.add<JsonObject>();
            o["ssid"] = ssid;
            o["rssi"] = WiFi.RSSI(i);
            o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
            if (seen.size() >= 25) break;
        }
    }
    sendJson(200, doc);
}

static void handlePostWifi() {
    if (!fromAp()) {
        server.send(403, "text/plain", "Nur im Hotspot");
        return;
    }
    const String ssid = server.arg("ssid");
    const String pass = server.arg("pass");
    if (ssid.isEmpty() || ssid.length() >= sizeof(testSsid)) {
        server.send(400, "text/plain", "Ungueltiger Netzwerkname");
        return;
    }
    if (pass.length() >= sizeof(testPass) || (!pass.isEmpty() && pass.length() < 8)) {
        server.send(400, "text/plain", "Passwort muss 8-63 Zeichen haben");
        return;
    }
    if (wifiTest == WifiTest::Pending || wifiTest == WifiTest::Testing || wifiTest == WifiTest::Ok) {
        server.send(409, "text/plain", "Verbindung wird bereits getestet");
        return;
    }
    strlcpy(testSsid, ssid.c_str(), sizeof(testSsid));
    strlcpy(testPass, pass.c_str(), sizeof(testPass));
    wifiTest = WifiTest::Pending;  // verbunden wird in hotspotLoop(), nachdem die Antwort raus ist
    wifiTestSince = millis();
    if (screen == Screen::Hotspot) drawHotspot();

    JsonDocument doc;
    doc["ok"] = true;
    sendJson(200, doc);
}

static void handleWifiStatus() {
    if (!fromAp()) {
        server.send(403, "text/plain", "Nur im Hotspot");
        return;
    }
    JsonDocument doc;
    switch (wifiTest) {
        case WifiTest::Pending:
        case WifiTest::Testing: doc["state"] = "testing"; break;
        case WifiTest::Ok:
            doc["state"] = "ok";
            doc["ip"] = WiFi.localIP().toString();
            doc["host"] = HOSTNAME;
            break;
        case WifiTest::Fail: doc["state"] = "fail"; break;
        default: doc["state"] = "idle"; break;
    }
    sendJson(200, doc);
}

static void setupWebServer() {
    server.on("/", HTTP_GET, handleRoot);
    for (const char *name : OGD_FILES)
        server.on(String("/ogd/") + name + ".csv", HTTP_GET, [name] { proxyOgd(name); });
    server.on("/api/config", HTTP_GET, handleGetConfig);
    server.on("/api/config", HTTP_POST, handlePostConfig);
    server.on("/api/display", HTTP_POST, handlePostDisplay);
    server.on("/api/scan", HTTP_GET, handleScan);
    server.on("/api/wifi", HTTP_POST, handlePostWifi);
    server.on("/api/wifi/status", HTTP_GET, handleWifiStatus);
    server.onNotFound([] {
        if (fromAp()) {
            // Captive Portal: Prüf-Adressen der Handys (/generate_204, /hotspot-detect.html, ...)
            // und alles andere landen auf der Einrichtungsseite
            server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
            server.send(302, "text/plain", "");
            return;
        }
        server.send(404, "text/plain", "Nicht gefunden");
    });
    server.begin();

    if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// ---------------------------------------------------------------- Touch
static void readTouchPoint(int &x, int &y) {
    const TS_Point p = touch.getPoint();
    x = constrain(map(p.x, TOUCH_X_MIN, TOUCH_X_MAX, 0, SCREEN_W), 0, SCREEN_W - 1);
    y = constrain(map(p.y, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, SCREEN_H), 0, SCREEN_H - 1);
}

// kurzes Tippen auf einem Bildschirm mit Knöpfen
static void handleTap(const int x, const int y) {
    switch (screen) {
        case Screen::Settings:
            if (hit(BTN_SET_WIFI, x, y)) startHotspot();
            else if (hit(BTN_SET_BACK, x, y)) showScreen(Screen::Main);
            break;
        case Screen::WifiAsk:
            if (hit(BTN_ASK_NEW, x, y)) {
                startHotspot();
            } else if (hit(BTN_ASK_RETRY, x, y)) {
                askDelay = WIFI_ASK_AGAIN_MS;
                offlineSince = millis();
                showScreen(Screen::Main);
            }
            break;
        case Screen::Hotspot:
            if (hotspotCanCancel && hit(BTN_HS_CANCEL, x, y) &&
                (wifiTest == WifiTest::Idle || wifiTest == WifiTest::Fail))
                stopHotspot();
            break;
        default:
            break;
    }
}

static void handleTouch(const uint32_t now) {
    if (touch.tirqTouched() && touch.touched()) lastTouchSeen = now;
    // Der Touch-Controller liefert beim Halten gelegentlich kurz "nicht gedrückt".
    // Erst nach RELEASE_DEBOUNCE_MS ohne Kontakt zählt es als losgelassen.
    const bool pressed = lastTouchSeen != 0 && now - lastTouchSeen < RELEASE_DEBOUNCE_MS;

    if (pressed) {
        if (touchStart == 0) {
            touchStart = now;
            readTouchPoint(touchX, touchY);
        }
        if (screen != Screen::Main || touchHandled) return;  // langes Drücken nur auf der Abfahrtsanzeige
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
            showScreen(Screen::Settings);
        }
        return;
    }

    if (touchStart != 0) {
        // losgelassen
        if (progressShown && screen == Screen::Main) drawRows();  // Balken wieder entfernen
        else if (!touchHandled && screen != Screen::Main) handleTap(touchX, touchY);
        touchStart = 0;
        touchHandled = false;
        progressShown = false;
    }
}

// ---------------------------------------------------------------- WLAN
// Verbindungswechsel erkennen, wiederverbinden und bei Bedarf am Display nachfragen
static void handleWifi(const uint32_t now) {
    const bool connected = WiFi.status() == WL_CONNECTED;
    if (connected != wasConnected) {
        wasConnected = connected;
        if (connected) {
            Serial.printf("WLAN ok, IP %s\n", WiFi.localIP().toString().c_str());
            askDelay = WIFI_ASK_FIRST_MS;
            errorText[0] = '\0';
            lastFetch = now - REFRESH_SECONDS * 1000UL;  // sofort abfragen
            if (screen == Screen::WifiAsk) showScreen(Screen::Main);
            else if (screen == Screen::Main) drawRows();
        } else {
            Serial.println("WLAN getrennt");
            offlineSince = now;
            haveData = false;
            rowCount = 0;
            lastFetchOk = false;
            strlcpy(errorText, "Kein WLAN - verbinde...", sizeof(errorText));
            if (screen == Screen::Main) {
                drawHeader();
                drawRows();
            }
        }
    }

    if (connected || hotspotActive || !wifiSsid[0]) return;

    if (now - lastWifiRetry >= WIFI_RETRY_MS) {
        lastWifiRetry = now;
        WiFi.begin(wifiSsid, wifiPass);
    }
    if (screen == Screen::Main && now - offlineSince >= askDelay) showScreen(Screen::WifiAsk);
}

// ---------------------------------------------------------------- Setup/Loop
void setup() {
    Serial.begin(115200);

    // RGB-LED ausschalten
    for (const int pin : {LED_R, LED_G, LED_B}) {
        pinMode(pin, OUTPUT);
        digitalWrite(pin, HIGH);
    }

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

    strlcpy(errorText, "Verbinde mit WLAN...", sizeof(errorText));

    WiFi.persistent(false);  // Zugangsdaten verwalten wir selbst im NVS
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);

    setupWebServer();
    configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
    lastFetch = millis() - REFRESH_SECONDS * 1000UL;

    if (wifiSsid[0]) {
        WiFi.begin(wifiSsid, wifiPass);
        offlineSince = lastWifiRetry = millis();
        showScreen(Screen::Main);
    } else {
        Serial.println("Keine WLAN-Daten - starte Hotspot");
        startHotspot();
    }
}

void loop() {
    server.handleClient();
    const uint32_t now = millis();
    handleTouch(now);
    if (hotspotActive) hotspotLoop(now);
    handleWifi(now);

    if (reloadRequested) {
        reloadRequested = false;
        haveData = false;
        rowCount = 0;
        page = 0;
        lastFetch = now - REFRESH_SECONDS * 1000UL;
        if (screen == Screen::Settings) showScreen(Screen::Main);
        else if (screen == Screen::Main) drawRows();
    }

    if (redrawRequested) {
        redrawRequested = false;
        if (screen == Screen::Main) drawRows();
    }

    // Abfahrten nur mit WLAN und nicht während der Einrichtung (die Abfrage blockiert kurz)
    if (!hotspotActive && WiFi.status() == WL_CONNECTED && now - lastFetch >= REFRESH_SECONDS * 1000UL) {
        lastFetch = now;
        lastFetchOk = fetchDepartures();
        if (lastFetchOk) haveData = true;
        if (page >= pageCount()) page = 0;
        lastPageSwitch = now;
        drawHeader();
        if (screen == Screen::Main) drawRows();
    }

    // Blättern, wenn mehr Linien als Platz am Display
    if (screen == Screen::Main && touchStart == 0 && haveData && pageCount() > 1 &&
        now - lastPageSwitch >= PAGE_MS) {
        lastPageSwitch = now;
        page = (page + 1) % pageCount();
        drawRows();
    }

    // Uhrzeit jede Sekunde neu zeichnen (blinkender Doppelpunkt)
    struct tm t;
    if (getLocalTime(&t, 0) && t.tm_sec != lastSecondDrawn) {
        lastSecondDrawn = t.tm_sec;
        drawHeader();
    }

    delay(5);
}
