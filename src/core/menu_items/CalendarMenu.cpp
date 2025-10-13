#include "CalendarMenu.h"
#include "core/display.h"
#include "core/mykeyboard.h"
#include "core/utils.h"
#include "core/wifi/wifi_common.h"
#include "secrets.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <time.h>

constexpr unsigned long UPDATE_INTERVAL = 300000; // 5 minuti
constexpr int SECONDS_IN_A_DAY = 86400;

// ==== CONNESSIONE WIFI ====
void CalendarMenu::connectWiFiIfNeeded() {
    if (WiFi.status() == WL_CONNECTED) {
        if (!this->clock_set) {
            configTime(TIMEZONE_OFFSET, DST_OFFSET, "pool.ntp.org", "time.google.com");
            this->clock_set = true;
        }
        return;
    }

    tft.fillScreen(bruceConfig.bgColor);
    tft.setTextColor(bruceConfig.priColor);
    tft.setTextSize(2);
    tft.setCursor(10, 20);
    tft.println("Connessione WiFi...");

    // Usa la funzione di connessione del progetto Bruce
    wifiConnecttoKnownNet();

    if (WiFi.status() != WL_CONNECTED) {
        tft.setCursor(10, 60);
        tft.setTextColor(TFT_RED);
        tft.println("Errore connessione!");
        delay(2000);
        return; // Esce se la connessione fallisce
    }

    configTime(TIMEZONE_OFFSET, DST_OFFSET, "pool.ntp.org", "time.google.com");
    this->clock_set = true;
}

// ==== FUNZIONI DATA/ORA ====
String CalendarMenu::getISODate(int daysOffset) {
    time_t now;
    time(&now);
    now += (daysOffset * SECONDS_IN_A_DAY);

    struct tm timeinfo;
    localtime_r(&now, &timeinfo);

    char buffer[11];
    strftime(buffer, sizeof(buffer), "%Y-%m-%d", &timeinfo);
    return String(buffer);
}

String CalendarMenu::getFormattedDate(int daysOffset) {
    time_t now;
    time(&now);
    now += (daysOffset * SECONDS_IN_A_DAY);

    struct tm timeinfo;
    localtime_r(&now, &timeinfo);

    const char *giorni[] = {"Dom", "Lun", "Mar", "Mer", "Gio", "Ven", "Sab"};
    char buffer[20];
    snprintf(
        buffer,
        sizeof(buffer),
        "%s %02d/%02d",
        giorni[timeinfo.tm_wday],
        timeinfo.tm_mday,
        timeinfo.tm_mon + 1
    );
    return String(buffer);
}

// ==== FETCH EVENTI DA GOOGLE CALENDAR ====
bool CalendarMenu::fetchEvents(int daysOffset, int daysRange) {
    log_i("Fetching events for offset: %d, range: %d", daysOffset, daysRange);
    if (WiFi.status() != WL_CONNECTED) {
        connectWiFiIfNeeded();
        if (WiFi.status() != WL_CONNECTED) return false;
    }

    if (accessToken.length() == 0) {
        if (!loadTokens()) {
            if (!performOAuthFlow()) { return false; }
        }
    }

    // Controlla se il token è scaduto e necessita di refresh
    if (expiryTime > 0 && time(nullptr) >= expiryTime) {
        log_i("Access token expired, refreshing...");
        showLoading();
        tft.println("Aggiorno token...");
        if (!refreshAccessToken()) {
            displayError("Refresh token fallito", true);
            return false;
        }
    }

    events.clear();

    HTTPClient http;
    String startDate = getISODate(daysOffset);
    String endDate = getISODate(daysOffset + daysRange - 1);

    char url[512];
    snprintf(
        url,
        sizeof(url),
        "https://www.googleapis.com/calendar/v3/calendars/%s/"
        "events?timeMin=%sT00:00:00Z&timeMax=%sT23:59:59Z&singleEvents=true&orderBy=startTime&maxResults=20",
        CALENDAR_ID,
        startDate.c_str(),
        endDate.c_str()
    );

    log_d("Requesting URL: %s", url);
    http.begin(url);
    http.addHeader("Authorization", "Bearer " + accessToken);
    int httpCode = http.GET();
    log_d("Events GET request response code: %d", httpCode);

    if (httpCode == 401) { // Token scaduto o non valido (non autorizzato)
        log_w("Got 401 Unauthorized, attempting token refresh...");
        http.end();
        if (refreshAccessToken()) {
            return fetchEvents(daysOffset, daysRange); // Riprova con il nuovo token
        } else {
            // Se anche il refresh fallisce, cancella i token e richiedi una nuova autorizzazione
            LittleFS.remove("/calendar_token.json");
            accessToken = "";
            refreshToken = "";
            if (performOAuthFlow()) { return fetchEvents(daysOffset, daysRange); }
            return false;
        }
    }

    if (httpCode == 200) {
        String payload = http.getString();

        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, payload);

        if (!error) {
            for (JsonObject item : doc["items"].as<JsonArray>()) {
                CalendarEvent event;
                log_d("  - Found event: %s", (item["summary"] | "N/A"));
                event.summary = item["summary"] | "(Senza titolo)";

                if (!item["start"]["dateTime"].isNull()) {
                    String startDT = item["start"]["dateTime"].as<String>();
                    String endDT = item["end"]["dateTime"].as<String>();

                    // Estrai solo HH:MM
                    event.startTime = startDT.substring(11, 16);
                    event.endTime = endDT.substring(11, 16);
                    event.allDay = false;
                } else {
                    event.startTime = "";
                    event.endTime = "";
                    event.allDay = true;
                }

                events.push_back(event);
            }
        } else {
            log_e("deserializeJson() failed: %s", error.c_str());
            http.end();
            return false; // Fallimento nel parsing JSON
        }
    } else {
        log_e("HTTP GET failed, error: %s", http.errorToString(httpCode).c_str());
    }

    http.end();
    log_i("Fetch complete. Found %d events.", events.size());
    return true; // Successo, anche se non ci sono eventi. L'aggiornamento della UI è necessario.
}

// ==== INTERFACCIA GRAFICA ====
void CalendarMenu::drawHeader() {
    tft.fillRect(0, 0, tft.width(), 30, bruceConfig.priColor);
    tft.setTextColor(bruceConfig.bgColor);
    tft.setTextSize(2);
    tft.setCursor(10, 8);

    String title = "";

    switch (viewMode) {
        case 0: // Oggi
            title = "Oggi " + getFormattedDate(0);
            break;
        case 1: // Domani
            title = "Dom. " + getFormattedDate(1);
            break;
        case 2: // Settimana
            title = "Settimana";
            break;
    }

    tft.print(title);
}

void CalendarMenu::drawEvents() {
    int yPos = 40;
    tft.setTextSize(1);

    if (events.empty()) {
        tft.setTextColor(TFT_LIGHTGREY);
        tft.setCursor(10, yPos + 20);
        tft.println("Nessun evento");
        return;
    }

    for (size_t i = firstVisibleEvent; i < events.size() && yPos < tft.height() - 30; i++) {
        CalendarEvent &evt = events[i];

        // Orario evento
        tft.setTextColor(bruceConfig.secColor);
        tft.setCursor(5, yPos);

        if (evt.allDay) {
            tft.print("[Tutto il giorno]");
        } else {
            tft.print(evt.startTime);
            tft.print("-");
            tft.print(evt.endTime);
        }

        yPos += 12;

        // Titolo evento
        tft.setTextColor(bruceConfig.priColor);
        tft.setCursor(5, yPos);

        // Tronca il testo se troppo lungo
        String summary = evt.summary;
        if (summary.length() > (tft.width() / 6)) {
            summary = summary.substring(0, (tft.width() / 6) - 3) + "...";
        }
        tft.println(summary);

        yPos += 15;
    }
}

void CalendarMenu::drawFooter() {
    tft.fillRect(0, tft.height() - 15, tft.width(), 15, bruceConfig.secColor);
    tft.setTextColor(bruceConfig.bgColor);
    tft.setTextSize(1);
    tft.setCursor(5, tft.height() - 12);
    tft.print("< >: Cambia Vista  ^ v: Scorri");
}

void CalendarMenu::updateDisplay() {
    tft.fillScreen(bruceConfig.bgColor);
    drawHeader();
    drawEvents();
    drawFooter();
}

void CalendarMenu::showLoading() {
    tft.fillScreen(bruceConfig.bgColor);
    tft.setTextColor(bruceConfig.priColor);
    tft.setTextSize(2);
    tft.setCursor(40, 60);
    tft.print("Caricamento...");
}

// ==== FUNZIONI PRINCIPALI DELLA CLASSE ====
void CalendarMenu::optionsMenu() {
    options = {
        {"Visualizza Calendario", [=]() { calendarLoop(); }},
        {"Revoca Autorizzazione", [=]() {
             accessToken = "";
             refreshToken = "";
             expiryTime = 0;
             if (LittleFS.exists("/calendar_token.json")) {
                 LittleFS.remove("/calendar_token.json");
                 displaySuccess("Autorizzazione revocata.", true);
             } else {
                 displayInfo("Nessuna autorizzazione da revocare.", true);
             }
         }                },
    };
    addOptionToMainMenu();
    loopOptions(options, MENU_TYPE_SUBMENU, "Calendario");
}

void CalendarMenu::drawIcon(float scale) {
    clearIconArea();
    int iconW = scale * 40;
    int iconH = scale * 45;
    int iconX = iconCenterX - iconW / 2;
    int iconY = iconCenterY - iconH / 2;

    tft.drawRect(iconX, iconY, iconW, iconH, bruceConfig.priColor);
    tft.fillRect(iconX, iconY, iconW, 5, bruceConfig.priColor);

    // Anelli
    tft.drawRect(iconX + 5, iconY - 3, 4, 3, bruceConfig.priColor);
    tft.drawRect(iconX + iconW - 9, iconY - 3, 4, 3, bruceConfig.priColor);

    // Giorno
    tft.setTextColor(bruceConfig.priColor);
    tft.setTextSize(2);
    time_t now;
    time(&now);
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);
    tft.setCursor(iconX + 10, iconY + 15);
    tft.printf("%02d", timeinfo.tm_mday);
}

void CalendarMenu::drawIconImg() {
    drawImg(
        *bruceConfig.themeFS(),
        bruceConfig.getThemeItemImg(bruceConfig.theme.paths.clock), // Reverted to clock icon for now
        0,
        imgCenterY,
        true
    );
}

void CalendarMenu::calendarLoop() {
    connectWiFiIfNeeded();
    firstVisibleEvent = 0; // Resetta lo scroll all'inizio

    unsigned long lastUpdate = 0;

    log_i("Entering calendar loop...");
    if (WiFi.status() == WL_CONNECTED) {
        showLoading();
        if (fetchEvents(0, 1)) { // Carica eventi di oggi
            updateDisplay();
            lastUpdate = millis();
        } else {
            // L'errore viene già gestito da fetchEvents/OAuth
            log_e("Initial event fetch failed. Exiting calendar.");
            return;
        }
    } else {
        displayError("WiFi non connesso", true);
        delay(2000);
        return;
    }

    while (true) {
        bool needsUpdate = false;
        bool fetchNewEvents = false;

        if (check(UpPress)) {
            if (firstVisibleEvent > 0) {
                firstVisibleEvent--;
                needsUpdate = true;
            }
        }
        if (check(DownPress)) {
            // This logic needs to be more complex to know if we can scroll down
            // For now, let's assume we can if there are more events than we can see
            // A better way would be to calculate visible items
            if (firstVisibleEvent < events.size() - 1) {
                firstVisibleEvent++;
                needsUpdate = true;
            }
        }
        if (check(PrevPress)) {            // Tasto Sinistra
            viewMode = (viewMode + 2) % 3; // Cicla indietro: Settimana -> Domani -> Oggi
            firstVisibleEvent = 0;
            fetchNewEvents = true;
        }
        if (check(NextPress)) {            // Tasto Destra
            viewMode = (viewMode + 1) % 3; // Cicla avanti: Oggi -> Domani -> Settimana
            firstVisibleEvent = 0;
            fetchNewEvents = true;
        }
        if (check(EscPress)) { // Esci
            return;
        }

        if (fetchNewEvents) {
            showLoading();
            int offset = (viewMode == 1) ? 1 : 0;
            int range = (viewMode == 2) ? 7 : 1;
            if (fetchEvents(offset, range)) {
                updateDisplay();
                lastUpdate = millis();
            }
            delay(200); // Debounce
        } else if (needsUpdate) {
            updateDisplay();
            delay(100); // Debounce
        }

        if (millis() - lastUpdate > UPDATE_INTERVAL) {
            lastUpdate = millis();
            int offset = (viewMode == 1) ? 1 : 0;
            int range = (viewMode == 2) ? 7 : 1;
            if (fetchEvents(offset, range)) updateDisplay();
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

const char *TOKEN_FILE = "/calendar_token.json";

bool CalendarMenu::loadTokens() {
    log_d("Loading tokens from LittleFS...");
    if (LittleFS.exists(TOKEN_FILE)) {
        File file = LittleFS.open(TOKEN_FILE, "r");
        if (file) {
            JsonDocument doc;
            if (deserializeJson(doc, file) == DeserializationError::Ok) {
                accessToken = doc["access_token"].as<String>();
                refreshToken = doc["refresh_token"].as<String>();
                expiryTime = doc["expiry_time"] | 0;
                file.close();
                if (accessToken.length() > 0 && refreshToken.length() > 0) {
                    log_i("Tokens loaded successfully.");
                    return true;
                }
            }
            file.close();
        }
    }
    log_w("Could not load tokens.");
    return false;
}

void CalendarMenu::saveTokens() {
    JsonDocument doc;
    doc["access_token"] = accessToken;
    doc["refresh_token"] = refreshToken;
    doc["expiry_time"] = expiryTime;

    File file = LittleFS.open(TOKEN_FILE, "w");
    if (file) {
        if (serializeJson(doc, file) == 0) {
            log_e("Failed to write to token file");
        } else {
            log_i("Tokens saved to LittleFS.");
        }
        file.close();
    } else {
        log_e("Failed to open token file for writing");
    }
}

bool CalendarMenu::refreshAccessToken() {
    log_i("Attempting to refresh access token...");
    if (refreshToken.length() == 0) return false;

    HTTPClient http;
    http.begin("https://oauth2.googleapis.com/token");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String postData = "client_id=" + String(GOOGLE_CLIENT_ID) +
                      "&client_secret=" + String(GOOGLE_CLIENT_SECRET) + "&refresh_token=" + refreshToken +
                      "&grant_type=refresh_token";

    int httpCode = http.POST(postData);
    log_d("Refresh token response code: %d", httpCode);
    if (httpCode == 200) {
        JsonDocument doc;
        if (deserializeJson(doc, http.getStream()) == DeserializationError::Ok) {
            accessToken = doc["access_token"].as<String>();
            expiryTime = time(nullptr) + doc["expires_in"].as<long>();
            saveTokens();
            http.end();
            log_i("Access token refreshed successfully.");
            return true;
        }
    }
    http.end();
    log_e("Failed to refresh access token.");
    return false;
}

bool CalendarMenu::performOAuthFlow() {
    log_i("Starting OAuth device flow...");
    HTTPClient http;
    http.begin("https://oauth2.googleapis.com/device/code");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String postData =
        "client_id=" + String(GOOGLE_CLIENT_ID) + "&scope=https://www.googleapis.com/auth/calendar.readonly";

    int httpCode = http.POST(postData);
    log_d("Device code request response code: %d", httpCode);
    if (httpCode != 200) {
        String errorMsg = "Errore OAuth: " + String(httpCode);
        if (httpCode > 0) errorMsg += " " + http.errorToString(httpCode);
        displayError(errorMsg, true);
        http.end();
        return false;
    }

    String deviceCode, userCode, verificationUrl;
    JsonDocument doc;
    if (deserializeJson(doc, http.getStream()) == DeserializationError::Ok) {
        deviceCode = doc["device_code"].as<String>();
        userCode = doc["user_code"].as<String>();
        verificationUrl = doc["verification_url"].as<String>();
    } else {
        displayError("Errore JSON (device code)", true);
        http.end();
        return false;
    }
    http.end();

    log_d("Verification URL: %s", verificationUrl.c_str());
    log_d("User Code: %s", userCode.c_str());

    // Mostra le istruzioni all'utente
    drawMainBorderWithTitle("Autorizzazione Calendario");
    padprintln("");
    padprintln("1. Vai su:");
    padprintln(verificationUrl, 2);
    padprintln("");
    padprintln("2. Inserisci il codice:");
    padprintln(userCode, 2);
    padprintln("");
    padprintln("In attesa di autorizzazione...");

    // Polling per i token
    unsigned long startTime = millis();
    while (millis() - startTime < 300000) { // Timeout 5 minuti
        http.begin("https://oauth2.googleapis.com/token");
        http.addHeader("Content-Type", "application/x-www-form-urlencoded");
        postData = "client_id=" + String(GOOGLE_CLIENT_ID) +
                   "&client_secret=" + String(GOOGLE_CLIENT_SECRET) + "&device_code=" + deviceCode +
                   "&grant_type=urn:ietf:params:oauth:grant-type:device_code";

        httpCode = http.POST(postData);
        log_d("Polling for token, response code: %d", httpCode);
        if (httpCode == 200) {
            if (deserializeJson(doc, http.getStream()) == DeserializationError::Ok) {
                accessToken = doc["access_token"].as<String>();
                refreshToken = doc["refresh_token"].as<String>();
                expiryTime = time(nullptr) + doc["expires_in"].as<long>();
                saveTokens();
                displaySuccess("Autorizzazione completata!", true);
                http.end();
                return true;
            }
        } else {
            String payload = http.getString();
            if (payload.indexOf("authorization_pending") == -1) {
                displayError("Errore autorizzazione", true);
                http.end();
                return false;
            }
        }
        http.end();
        delay(5000); // Polling interval
    }

    displayError("Timeout autorizzazione", true);
    return false;
}
