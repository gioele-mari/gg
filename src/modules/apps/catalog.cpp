// Image catalog over HTTPS: profile list filtered by initial, then one picture at a time.
// Server and API key live only on the device (/catalog.json), never in the source.
#include "catalog.h"
#include "apps_common.h"
#include "catalog_cert.h"
#include "core/mykeyboard.h"
#include "core/utils.h"
#include "core/wifi/wifi_common.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <PNGdec.h>
#include <WiFiClientSecure.h>
#include <algorithm>
#include <esp_heap_caps.h>
#include <new>

namespace {

const char *const CONFIG_PATH = "/catalog.json";
constexpr int PER_PAGE = 6;
constexpr size_t MAX_IMAGES = 40;
constexpr int MAX_DOWNLOAD = 900000;
constexpr int STRIP_H = 16;

struct Config {
    String host;
    String apiKey;
};

struct Profile {
    String name;
    int age = 0;
    int images = 0;
};

Config config;

void loadConfig() {
    File file = LittleFS.open(CONFIG_PATH, FILE_READ);
    if (!file) return;
    JsonDocument doc;
    if (!deserializeJson(doc, file)) {
        config.host = doc["host"] | "";
        config.apiKey = doc["apiKey"] | "";
    }
    file.close();
}

void saveConfig() {
    File file = LittleFS.open(CONFIG_PATH, FILE_WRITE);
    if (!file) return;
    JsonDocument doc;
    doc["host"] = config.host;
    doc["apiKey"] = config.apiKey;
    serializeJson(doc, file);
    file.close();
}

void editHost() {
    String value = keyboard(config.host, 76, "Server (senza https://):");
    if (value == "\x1B") return;
    value.trim();
    if (value.startsWith("https://")) value = value.substring(8);
    while (value.endsWith("/")) value.remove(value.length() - 1);
    config.host = value;
    saveConfig();
}

void editApiKey() {
    // The stored key is never put back on screen
    String value = keyboard("", 76, "Chiave API:", true);
    if (value == "\x1B") return;
    value.trim();
    if (!value.length()) return;
    config.apiKey = value;
    saveConfig();
}

String urlEncode(const String &text) {
    String out;
    for (size_t i = 0; i < text.length(); i++) {
        uint8_t c = text[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            char hex[4];
            snprintf(hex, sizeof hex, "%%%02X", c);
            out += hex;
        }
    }
    return out;
}

// The font has no accented letters
String printable(const String &text) {
    String out;
    for (size_t i = 0; i < text.length(); i++) out += (uint8_t)text[i] < 128 ? text[i] : '?';
    return out;
}

bool beginRequest(HTTPClient &http, WiFiClientSecure &client, const String &path) {
    client.setCACert(CATALOG_ROOT_CA); // the server certificate is verified
    http.setTimeout(15000);
    http.setReuse(false);
    http.useHTTP10(true);
    if (!http.begin(client, "https://" + config.host + path)) return false;
    http.addHeader("X-API-Key", config.apiKey);
    return true;
}

String httpError(int code) {
    if (code == 401 || code == 403) return "Chiave API non valida";
    if (code > 0) return "Errore server " + String(code);
    return "Server non raggiungibile";
}

// Downloads a JSON answer, keeping only the fields in `filter`
bool getJson(const String &path, JsonDocument &filter, JsonDocument &doc, String &error) {
    WiFiClientSecure client;
    HTTPClient http;
    if (!beginRequest(http, client, path)) {
        error = "Errore di rete";
        return false;
    }
    int code = http.GET();
    if (code != 200) {
        error = httpError(code);
        http.end();
        return false;
    }
    DeserializationError failure =
        deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (failure) {
        error = "Risposta non valida";
        return false;
    }
    return true;
}

void fetchProfiles(int page, char initial, std::vector<Profile> &profiles, int &pages, String &status) {
    profiles.clear();
    status = "";
    String path = "/api/profiles?per_page=" + String(PER_PAGE) + "&page=" + String(page) + "&sort_by=name";
    if (initial) path += "&initial=" + String(initial);

    JsonDocument filter;
    filter["total_pages"] = true;
    filter["items"][0]["name"] = true;
    filter["items"][0]["age"] = true;
    filter["items"][0]["image_count"] = true;
    JsonDocument doc;
    if (!getJson(path, filter, doc, status)) return;

    pages = max(1, (int)(doc["total_pages"] | 1));
    for (JsonObject item : doc["items"].as<JsonArray>()) {
        if (profiles.size() >= PER_PAGE) break;
        Profile p;
        p.name = item["name"] | "";
        p.age = item["age"] | 0;
        p.images = item["image_count"] | 0;
        profiles.push_back(p);
    }
    if (profiles.empty()) status = "Nessun profilo";
}

String imagesPath(const Profile &p) {
    return "/api/profiles/" + urlEncode(p.name) + "/" + String(p.age) + "/images";
}

bool fetchImageList(const Profile &p, std::vector<String> &names, String &error) {
    names.clear();
    JsonDocument filter;
    filter[0]["filename"] = true;
    JsonDocument doc;
    if (!getJson(imagesPath(p), filter, doc, error)) return false;
    for (JsonObject item : doc.as<JsonArray>()) {
        if (names.size() >= MAX_IMAGES) break;
        names.push_back(item["filename"] | "");
    }
    // Numeric order: 0, 1, 2, ... 10
    std::sort(names.begin(), names.end(), [](const String &a, const String &b) {
        return a.toInt() < b.toInt();
    });
    if (names.empty()) {
        error = "Nessuna immagine";
        return false;
    }
    return true;
}

void *bigAlloc(size_t size) {
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(size);
}

// ---- PNG scaled on the fly: every source row is averaged into its destination row ----
struct Scaler {
    PNG *png;
    uint16_t *frame; // frameW x frameH, in display byte order
    uint16_t *line;
    uint16_t *xmap;
    uint32_t *sum; // 4 values per destination column: r, g, b, count
    int frameW, frameH, srcW, srcH, dstW, dstH, offX, offY, row;
};

Scaler *scaler = nullptr;

void flushRow() {
    Scaler &s = *scaler;
    if (s.row < 0) return;
    for (int x = 0; x < s.dstW; x++) {
        uint32_t *v = s.sum + 4 * x;
        if (!v[3]) continue;
        uint16_t color = ((v[0] / v[3]) << 11) | ((v[1] / v[3]) << 5) | (v[2] / v[3]);
        s.frame[(s.offY + s.row) * s.frameW + s.offX + x] = (color >> 8) | (color << 8);
    }
}

int scaleLine(PNGDRAW *draw) {
    Scaler &s = *scaler;
    s.png->getLineAsRGB565(draw, s.line, PNG_RGB565_LITTLE_ENDIAN, 0xffffffff);
    int row = (int)((uint32_t)draw->y * s.dstH / s.srcH);
    if (row != s.row) {
        flushRow();
        memset(s.sum, 0, sizeof(uint32_t) * 4 * s.dstW);
        s.row = row;
    }
    for (int x = 0; x < s.srcW; x++) {
        uint16_t c = s.line[x];
        uint32_t *v = s.sum + 4 * s.xmap[x];
        v[0] += c >> 11;
        v[1] += (c >> 5) & 63;
        v[2] += c & 31;
        v[3]++;
    }
    return 1;
}

bool decodePng(uint8_t *data, int length, uint16_t *frame, int frameW, int frameH, String &error) {
    void *memory = bigAlloc(sizeof(PNG));
    if (!memory) {
        error = "Memoria insufficiente";
        return false;
    }
    Scaler s = {};
    s.png = new (memory) PNG();
    s.frame = frame;
    s.frameW = frameW;
    s.frameH = frameH;
    s.row = -1;
    bool ok = false;

    if (s.png->openRAM(data, length, scaleLine) != PNG_SUCCESS) {
        error = "PNG non valido";
    } else {
        s.srcW = s.png->getWidth();
        s.srcH = s.png->getHeight();
        if (s.srcW < 1 || s.srcH < 1 || s.srcW > 2048 || s.srcH > 4096) {
            error = "Immagine troppo grande";
        } else {
            // Fit inside the frame keeping the aspect ratio
            if (s.srcW * frameH >= s.srcH * frameW) {
                s.dstW = frameW;
                s.dstH = max(1, s.srcH * frameW / s.srcW);
            } else {
                s.dstH = frameH;
                s.dstW = max(1, s.srcW * frameH / s.srcH);
            }
            s.offX = (frameW - s.dstW) / 2;
            s.offY = (frameH - s.dstH) / 2;
            s.line = (uint16_t *)bigAlloc(s.srcW * 2);
            s.xmap = (uint16_t *)bigAlloc(s.srcW * 2);
            s.sum = (uint32_t *)bigAlloc(sizeof(uint32_t) * 4 * s.dstW);
            if (!s.line || !s.xmap || !s.sum) {
                error = "Memoria insufficiente";
            } else {
                for (int x = 0; x < s.srcW; x++) s.xmap[x] = (uint32_t)x * s.dstW / s.srcW;
                memset(frame, 0, (size_t)frameW * frameH * 2);
                scaler = &s;
                ok = s.png->decode(nullptr, 0) == PNG_SUCCESS;
                if (ok) flushRow();
                else error = "Decodifica fallita";
                scaler = nullptr;
            }
            free(s.line);
            free(s.xmap);
            free(s.sum);
        }
        s.png->close();
    }
    s.png->~PNG();
    free(memory);
    return ok;
}

bool fetchImage(
    const Profile &p, const String &file, uint16_t *frame, int frameW, int frameH, String &error
) {
    uint8_t *data = nullptr;
    int length = 0, received = 0;
    { // the TLS connection is closed before decoding, to free its memory
        WiFiClientSecure client;
        HTTPClient http;
        if (!beginRequest(http, client, imagesPath(p) + "/" + urlEncode(file))) {
            error = "Errore di rete";
            return false;
        }
        int code = http.GET();
        if (code != 200) {
            error = httpError(code);
            http.end();
            return false;
        }
        length = http.getSize();
        if (length <= 0 || length > MAX_DOWNLOAD) {
            error = "Immagine non valida";
            http.end();
            return false;
        }
        data = (uint8_t *)bigAlloc(length);
        if (!data) {
            error = "Memoria insufficiente";
            http.end();
            return false;
        }
        WiFiClient *stream = http.getStreamPtr();
        uint32_t start = millis();
        while (received < length && millis() - start < 25000 &&
               (http.connected() || stream->available())) {
            int available = stream->available();
            if (available <= 0) {
                vTaskDelay(5 / portTICK_PERIOD_MS);
                continue;
            }
            received += stream->readBytes(data + received, min(available, length - received));
        }
        http.end();
    }
    bool ok = false;
    if (received < length) error = "Download incompleto";
    else ok = decodePng(data, length, frame, frameW, frameH, error);
    free(data);
    return ok;
}

// Tap on the right half or NEXT: next picture. Left half or PREV: previous. SEL or "x": back.
void showImages(const Profile &p) {
    displayTextLine("Carico...");
    std::vector<String> names;
    String error;
    if (!fetchImageList(p, names, error)) {
        displayError(error, true);
        return;
    }
    const int frameW = tftWidth, frameH = tftHeight - STRIP_H;
    uint16_t *frame = (uint16_t *)bigAlloc((size_t)frameW * frameH * 2);
    if (!frame) {
        displayError("Memoria insufficiente", true);
        return;
    }

    {
        RawTouchScope touchScope;
        tft.fillScreen(bruceConfig.bgColor);
        TouchFooter();
        int index = 0, total = names.size();
        bool load = true, done = false;

        while (!done) {
            if (load) {
                load = false;
                tft.fillRect(0, frameH, tftWidth, STRIP_H, bruceConfig.bgColor);
                tft.setTextSize(FP);
                tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
                tft.drawCentreString("Carico...", tftWidth / 2, frameH + 4, 1);
                String info;
                if (fetchImage(p, names[index], frame, frameW, frameH, error)) {
                    bool swap = tft.getSwapBytes();
                    tft.setSwapBytes(false);
                    tft.pushImage(0, 0, frameW, frameH, frame);
                    tft.setSwapBytes(swap);
                    info = printable(p.name).substring(0, 18) + " " + String(index + 1) + "/" + String(total);
                } else {
                    tft.fillRect(0, 0, frameW, frameH, bruceConfig.bgColor);
                    info = error;
                }
                drawAppButton(2, 2, 26, 22, "x", false);
                tft.fillRect(0, frameH, tftWidth, STRIP_H, bruceConfig.bgColor);
                tft.setTextSize(FP);
                tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
                tft.drawCentreString(info, tftWidth / 2, frameH + 4, 1);
                touchPoint.pressed = false; // taps made while downloading are ignored
            }

            int step = 0;
            if (check(EscPress) || check(SelPress)) done = true;
            if (check(PrevPress)) step = -1;
            if (check(NextPress)) step = 1;
            int x, y;
            if (takeTap(x, y)) {
                if (x < 34 && y < 30) done = true;
                else step = x < tftWidth / 2 ? -1 : 1;
            }
            if (!done && step) {
                index = (index + step + total) % total;
                load = true;
            }
            vTaskDelay(10 / portTICK_PERIOD_MS);
        }
    }
    free(frame);
}

void pickInitial(char &initial) {
    options = {
        {"Tutti", [&initial]() { initial = 0; }}
    };
    for (char c = 'A'; c <= 'Z'; c++)
        options.push_back({String(c), [&initial, c]() { initial = c; }});
    loopOptions(options);
}

} // namespace

void catalogApp() {
    loadConfig();
    if (!config.host.length()) editHost();
    if (!config.host.length()) return;
    if (!config.apiKey.length()) editApiKey();
    if (!config.apiKey.length()) return;
    if (!WiFi.isConnected()) {
        wifiConnectMenu();
        if (!WiFi.isConnected()) return;
    }

    enum Action { NONE, RELOAD, NEXT_PAGE, PREV_PAGE, LETTER, SERVER, KEY };
    std::vector<Profile> profiles;
    String status;
    char initial = 0;
    int page = 1, pages = 1, index = 0;
    bool reload = true;
    returnToMenu = false;

    while (!returnToMenu) {
        if (reload) {
            displayTextLine("Carico...");
            fetchProfiles(page, initial, profiles, pages, status);
            reload = false;
            index = 0;
        }

        int chosen = -1;
        Action action = NONE;
        options = {};
        if (status.length()) options.push_back({status, [&action]() { action = RELOAD; }});
        for (size_t i = 0; i < profiles.size(); i++) {
            const Profile &p = profiles[i];
            String label = printable(p.name) + ", " + String(p.age) + " (" + String(p.images) + ")";
            options.push_back({label, [&chosen, i]() { chosen = i; }});
        }
        String position = String(page) + "/" + String(pages);
        if (page < pages) options.push_back({"Pagina dopo " + position, [&action]() { action = NEXT_PAGE; }});
        if (page > 1) options.push_back({"Pagina prima " + position, [&action]() { action = PREV_PAGE; }});
        String letter = initial ? String(initial) : String("tutte");
        options.push_back({"Lettera: " + letter, [&action]() { action = LETTER; }});
        options.push_back({"Server", [&action]() { action = SERVER; }});
        options.push_back({"Chiave API", [&action]() { action = KEY; }});
        addOptionToMainMenu();

        index = loopOptions(options, MENU_TYPE_REGULAR, "Catalogo", index);
        if (index < 0 || returnToMenu) break; // Esc or "Main Menu"

        if (chosen >= 0) {
            showImages(profiles[chosen]);
            continue;
        }
        switch (action) {
            case RELOAD: reload = true; break;
            case NEXT_PAGE:
                page++;
                reload = true;
                break;
            case PREV_PAGE:
                page--;
                reload = true;
                break;
            case LETTER:
                pickInitial(initial);
                page = 1;
                reload = true;
                break;
            case SERVER:
                editHost();
                reload = true;
                break;
            case KEY:
                editApiKey();
                reload = true;
                break;
            default: break;
        }
    }
}
