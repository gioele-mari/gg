#ifndef __MAIN_MENU_H__
#define __MAIN_MENU_H__

#include <MenuItemInterface.h>

#include "menu_items/BleMenu.h"
#include "menu_items/CalendarMenu.h"
#include "menu_items/ClockMenu.h"
#include "menu_items/ConfigMenu.h"
#include "menu_items/ConnectMenu.h"
#include "menu_items/EthernetMenu.h"
#include "menu_items/FileMenu.h"
#ifndef NO_GPS
#include "menu_items/GpsMenu.h"
#endif
#include "menu_items/IRMenu.h"
#include "menu_items/OthersMenu.h"
#include "menu_items/WifiMenu.h"

class MainMenu {
public:
    FileMenu fileMenu;
    BleMenu bleMenu;
    ClockMenu clockMenu;
    CalendarMenu calendarMenu;
    ConnectMenu connectMenu;
    ConfigMenu configMenu;
#ifndef NO_GPS
    GpsMenu gpsMenu;
#endif
    IRMenu irMenu;
    OthersMenu othersMenu;
    WifiMenu wifiMenu;
#if !defined(LITE_VERSION)
    EthernetMenu ethernetMenu;
#endif

    MainMenu();
    ~MainMenu();

    void begin(void);
    std::vector<MenuItemInterface *> getItems(void) { return _menuItems; }
    void hideAppsMenu();

private:
    int _currentIndex = 0;
    int _totalItems = 0;
    std::vector<MenuItemInterface *> _menuItems;
};
extern MainMenu mainMenu;

#endif
