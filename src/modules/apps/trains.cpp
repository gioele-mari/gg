// Departures from ViaggiaTreno: station search, optional destination filter and train detail
#include "trains.h"
#include "core/display.h"
#include "core/mykeyboard.h"
#include "core/scrollableTextArea.h"
#include "core/utils.h"
#include "core/wifi/wifi_common.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <globals.h>

namespace {

const char *const API = "http://www.viaggiatreno.it/infomobilita/resteasy/viaggiatreno/";
const char *const CONFIG_PATH = "/trains.json";
constexpr size_t MAX_TRAINS = 8;
constexpr size_t MAX_CANDIDATES = 16; // departures checked when a destination is set

struct Station {
    String name;
    String code;
};

struct Train {
    String time, name, dest, platform, origin, arrival;
    int number = 0;
    int delay = 0;
    bool running = false;
    uint64_t date = 0;
};

Station from, to;

void loadStations() {
    File file = LittleFS.open(CONFIG_PATH, FILE_READ);
    if (!file) return;
    JsonDocument doc;
    if (!deserializeJson(doc, file)) {
        from.name = doc["fromName"] | "";
        from.code = doc["fromCode"] | "";
        to.name = doc["toName"] | "";
        to.code = doc["toCode"] | "";
    }
    file.close();
}

void saveStations() {
    File file = LittleFS.open(CONFIG_PATH, FILE_WRITE);
    if (!file) return;
    JsonDocument doc;
    doc["fromName"] = from.name;
    doc["fromCode"] = from.code;
    doc["toName"] = to.name;
    doc["toCode"] = to.code;
    serializeJson(doc, file);
    file.close();
}

// ---- Italian local time, independent from the clock settings of the device ----
time_t lastSundayAt1Utc(int year, int month) {
    // Days since 1970-01-01 of the 31st (March and October both have 31 days)
    int y = month <= 2 ? year - 1 : year;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + 30;
    long days = era * 146097L + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468L;
    int weekday = (days + 4) % 7; // 0 = Sunday
    return (time_t)(days - weekday) * 86400 + 3600;
}

time_t toItalianTime(time_t utc) {
    struct tm g;
    gmtime_r(&utc, &g);
    int year = g.tm_year + 1900;
    bool dst = utc >= lastSundayAt1Utc(year, 3) && utc < lastSundayAt1Utc(year, 10);
    return utc + (dst ? 7200 : 3600);
}

String hhmm(uint64_t ms) {
    time_t local = toItalianTime((time_t)(ms / 1000));
    char out[6];
    snprintf(out, sizeof out, "%02d:%02d", (int)((local / 3600) % 24), (int)((local / 60) % 60));
    return String(out);
}

bool utcNow(time_t &out) {
    static WiFiUDP udp;
    static NTPClient ntp(udp, "pool.ntp.org", 0, 60000);
    static bool started = false, synced = false;
    if (!started) {
        ntp.begin();
        started = true;
    }
    if (ntp.update()) synced = true;
    if (!synced) synced = ntp.forceUpdate();
    out = ntp.getEpochTime();
    return synced;
}

// ---- HTTP ----
// The service sometimes answers 403: retry once
int httpGet(HTTPClient &http, const String &url) {
    int code = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        http.begin(url);
        http.useHTTP10(true); // no chunked encoding, so the body can be parsed as a stream
        http.setUserAgent("Mozilla/5.0");
        http.setTimeout(10000);
        code = http.GET();
        if (code != 403) break;
        http.end();
        vTaskDelay(1500 / portTICK_PERIOD_MS);
    }
    return code;
}

String httpError(int code) {
    return code > 0 ? "Errore server " + String(code) : String("Rete non raggiungibile");
}

String detailUrl(const Train &t) {
    char tail[64];
    snprintf(
        tail, sizeof tail, "andamentoTreno/%s/%d/%llu", t.origin.c_str(), t.number,
        (unsigned long long)t.date
    );
    return String(API) + tail;
}

// Does the train stop at `to` after `from`? 1 = yes, 0 = no, -1 = network error
int stopsAtDestination(Train &t) {
    HTTPClient http;
    if (httpGet(http, detailUrl(t)) != 200) {
        http.end();
        return -1;
    }
    JsonDocument filter;
    filter["fermate"][0]["id"] = true;
    filter["fermate"][0]["programmata"] = true;
    JsonDocument doc;
    DeserializationError error =
        deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (error) return -1;
    bool pastOrigin = false;
    for (JsonObject stop : doc["fermate"].as<JsonArray>()) {
        const char *id = stop["id"] | "";
        if (!pastOrigin) {
            pastOrigin = from.code == id;
            continue;
        }
        if (to.code == id) {
            t.arrival = stop["programmata"].isNull() ? String("--:--")
                                                     : hhmm(stop["programmata"].as<uint64_t>());
            return 1;
        }
    }
    return 0;
}

// Fills `trains`; `status` explains why the list is empty
void fetchDepartures(std::vector<Train> &trains, String &status) {
    trains.clear();
    status = "";
    time_t utc;
    if (!utcNow(utc)) {
        status = "Ora non disponibile";
        return;
    }
    time_t local = toItalianTime(utc);
    struct tm now;
    gmtime_r(&local, &now);
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const MO[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char when[80];
    snprintf(
        when, sizeof when, "%s%%20%s%%20%02d%%20%d%%20%02d:%02d:%02d%%20GMT+0%d00", WD[now.tm_wday],
        MO[now.tm_mon], now.tm_mday, now.tm_year + 1900, now.tm_hour, now.tm_min, now.tm_sec,
        (int)((local - utc) / 3600)
    );

    size_t limit = to.code.length() ? MAX_CANDIDATES : MAX_TRAINS;
    std::vector<Train> found;
    {
        HTTPClient http;
        int code = httpGet(http, String(API) + "partenze/" + from.code + "/" + when);
        if (code != 200) {
            http.end();
            status = httpError(code);
            return;
        }
        JsonDocument filter; // the answer is large: keep only the fields used here
        const char *const KEYS[] = {
            "compOrarioPartenza", "compNumeroTreno", "destinazione", "ritardo", "circolante",
            "binarioEffettivoPartenzaDescrizione", "binarioProgrammatoPartenzaDescrizione",
            "codOrigine", "numeroTreno", "dataPartenzaTreno"
        };
        for (const char *key : KEYS) filter[0][key] = true;
        JsonDocument doc;
        DeserializationError error =
            deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
        http.end();
        if (error) {
            status = "Dati non validi";
            return;
        }
        for (JsonObject o : doc.as<JsonArray>()) {
            if (found.size() >= limit) break;
            Train t;
            t.time = o["compOrarioPartenza"] | "--:--";
            t.name = o["compNumeroTreno"] | "";
            t.dest = o["destinazione"] | "?";
            const char *platform = o["binarioEffettivoPartenzaDescrizione"] | (const char *)nullptr;
            if (!platform) platform = o["binarioProgrammatoPartenzaDescrizione"] | "-";
            t.platform = platform;
            t.running = (o["circolante"] | false) && !o["ritardo"].isNull();
            t.delay = o["ritardo"] | 0;
            t.origin = o["codOrigine"] | "";
            t.number = o["numeroTreno"] | 0;
            t.date = o["dataPartenzaTreno"].as<uint64_t>();
            found.push_back(t);
        }
    }

    int failures = 0;
    for (size_t i = 0; i < found.size() && trains.size() < MAX_TRAINS; i++) {
        if (to.code.length()) {
            displayTextLine("Controllo " + String(i + 1) + "/" + String(found.size()));
            if (check(EscPress)) break;
            int result = stopsAtDestination(found[i]);
            if (result < 0 && ++failures >= 3) break;
            if (result != 1) continue;
        }
        trains.push_back(found[i]);
    }
    if (trains.empty()) {
        if (failures >= 3) status = "Rete instabile";
        else status = to.code.length() ? "Nessun diretto" : "Nessun treno";
    }
}

String delayText(const Train &t) {
    if (!t.running) return "prog";
    if (t.delay > 0) return "+" + String(t.delay);
    return "ok";
}

void showDetail(const Train &t) {
    displayTextLine("Carico...");
    JsonDocument doc;
    {
        HTTPClient http;
        int code = httpGet(http, detailUrl(t));
        if (code != 200) {
            http.end();
            displayError(httpError(code), true);
            return;
        }
        JsonDocument filter;
        filter["ritardo"] = true;
        const char *const KEYS[] = {
            "stazione", "programmata", "ritardo", "actualFermataType",
            "binarioEffettivoArrivoDescrizione", "binarioProgrammatoArrivoDescrizione"
        };
        for (const char *key : KEYS) filter["fermate"][0][key] = true;
        DeserializationError error =
            deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
        http.end();
        if (error) {
            displayError("Dati non validi", true);
            return;
        }
    }

    drawMainBorderWithTitle(t.name);
    int top = BORDER_PAD_Y + FM * LH + 4;
    ScrollableTextArea area(FP, 10, top, tftWidth - 20, tftHeight - top - 8, false, true);
    area.addLine("Destinazione: " + t.dest);
    int delay = doc["ritardo"] | 0;
    area.addLine("Ritardo: " + String(delay) + " min");
    area.addLine("* = fermata superata");
    for (JsonObject stop : doc["fermate"].as<JsonArray>()) {
        bool passed = (stop["actualFermataType"] | 0) != 0;
        String line = passed ? "* " : "  ";
        line += stop["programmata"].isNull() ? String("--:--") : hhmm(stop["programmata"].as<uint64_t>());
        line += " ";
        line += stop["stazione"] | "?";
        const char *platform = stop["binarioEffettivoArrivoDescrizione"] | (const char *)nullptr;
        if (!platform) platform = stop["binarioProgrammatoArrivoDescrizione"] | (const char *)nullptr;
        int stopDelay = stop["ritardo"] | 0;
        if (passed) line += " +" + String(stopDelay);
        else if (platform) line += " bin " + String(platform);
        area.addLine(line);
    }
    area.show(); // PREV/NEXT scroll, SEL closes
    EscPress = false; // a stray "back" tap must not close the train list too
}

// Asks for a name and lets the user pick one of the matching stations
bool pickStation(const String &title, Station &station) {
    String query = keyboard("", 14, title);
    if (query == "\x1B") return false;
    query.trim();
    if (query.length() < 2) return false;

    String encoded;
    for (size_t i = 0; i < query.length(); i++) {
        char c = query[i];
        if (isalnum((uint8_t)c)) encoded += (char)toupper((uint8_t)c);
        else if (c == ' ') encoded += "%20";
    }
    displayTextLine("Cerco...");
    String body;
    {
        HTTPClient http;
        int code = httpGet(http, String(API) + "autocompletaStazione/" + encoded);
        if (code != 200) {
            http.end();
            displayError(httpError(code), true);
            return false;
        }
        body = http.getString();
        http.end();
    }

    bool picked = false;
    options = {};
    int pos = 0;
    while (pos < (int)body.length() && options.size() < MAX_TRAINS) {
        int end = body.indexOf('\n', pos);
        if (end < 0) end = body.length();
        String line = body.substring(pos, end);
        pos = end + 1;
        line.trim();
        int bar = line.indexOf('|');
        if (bar <= 0) continue;
        String name = line.substring(0, bar), id = line.substring(bar + 1);
        options.push_back({name, [&station, &picked, name, id]() {
                               station.name = name;
                               station.code = id;
                               picked = true;
                           }});
    }
    if (options.empty()) {
        displayError("Nessuna stazione", true);
        return false;
    }
    loopOptions(options);
    return picked;
}

} // namespace

void trainsApp() {
    if (!WiFi.isConnected()) {
        wifiConnectMenu();
        if (!WiFi.isConnected()) return;
    }
    loadStations();

    enum Action { NONE, SET_FROM, SET_TO, CLEAR_TO, REFRESH };
    std::vector<Train> trains;
    String status;
    bool refresh = true;
    int index = 0;
    returnToMenu = false;

    while (!returnToMenu) {
        if (!from.code.length()) {
            if (!pickStation("Stazione di partenza:", from)) return;
            saveStations();
            refresh = true;
        }
        if (refresh) {
            displayTextLine("Aggiorno...");
            fetchDepartures(trains, status);
            refresh = false;
        }

        int chosen = -1;
        Action action = NONE;
        options = {};
        if (status.length()) options.push_back({status, [&action]() { action = REFRESH; }});
        for (size_t i = 0; i < trains.size(); i++) {
            const Train &t = trains[i];
            String label = t.time + " " + delayText(t) + " " +
                           (t.arrival.length() ? "arr " + t.arrival : t.dest) + " bin " + t.platform;
            options.push_back({label, [&chosen, i]() { chosen = i; }});
        }
        options.push_back({"Aggiorna", [&action]() { action = REFRESH; }});
        options.push_back({"Da: " + from.name, [&action]() { action = SET_FROM; }});
        String destination = to.name.length() ? to.name : String("tutte");
        options.push_back({"A: " + destination, [&action]() { action = SET_TO; }});
        if (to.code.length()) options.push_back({"Togli destinazione", [&action]() { action = CLEAR_TO; }});
        addOptionToMainMenu();

        index = loopOptions(options, MENU_TYPE_REGULAR, "Treni", index);
        if (index < 0 || returnToMenu) break; // Esc or "Main Menu"

        if (chosen >= 0) {
            showDetail(trains[chosen]);
        } else if (action == REFRESH) {
            refresh = true;
        } else if (action == SET_FROM || action == SET_TO) {
            bool isFrom = action == SET_FROM;
            if (pickStation(isFrom ? "Stazione di partenza:" : "Destinazione:", isFrom ? from : to)) {
                saveStations();
                refresh = true;
                index = 0;
            }
        } else if (action == CLEAR_TO) {
            to = Station();
            saveStations();
            refresh = true;
            index = 0;
        }
    }
}
