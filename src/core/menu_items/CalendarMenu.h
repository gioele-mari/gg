// ============================================
// CalendarMenu.h
// ============================================
#ifndef __CALENDAR_MENU_H__
#define __CALENDAR_MENU_H__

#include "MenuItemInterface.h"
#include <vector>

// ==== STRUCT EVENTI ====
struct CalendarEvent {
    String summary;
    String startTime;
    String endTime;
    bool allDay;
};

class CalendarMenu : public MenuItemInterface {
public:
    CalendarMenu() : MenuItemInterface("Calendario") {}

    // Funzioni dell'interfaccia
    void optionsMenu(void) override;
    void drawIcon(float scale) override;
    void drawIconImg() override;
    bool getTheme() override { return bruceConfig.theme.calendar; }

private:
    // Funzioni specifiche del calendario
    void calendarLoop();
    void connectWiFiIfNeeded();

    // Funzioni per OAuth2
    bool loadTokens();
    void saveTokens();
    bool performOAuthFlow();
    bool refreshAccessToken();

    String getISODate(int daysOffset);
    String getFormattedDate(int daysOffset);
    bool fetchEvents(int daysOffset, int daysRange = 1);
    void drawHeader();
    void drawEvents();
    void drawFooter();
    void updateDisplay();
    void showLoading();

    // Variabili di stato
    std::vector<CalendarEvent> events;
    int viewMode = 0; // 0=oggi, 1=domani, 2=settimana
    bool clock_set = false;
    size_t firstVisibleEvent = 0;

    String accessToken;
    String refreshToken;
    time_t expiryTime = 0;
};

#endif
