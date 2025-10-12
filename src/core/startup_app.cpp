/**
 * @file startup_app.cpp
 * @author Rennan Cockles (https://github.com/rennancockles)
 * @brief Bruce startup apps
 * @version 0.1
 * @date 2024-11-20
 */

#include "startup_app.h"

#include "core/display.h"
#include "core/settings.h" // clock
#include "core/wifi/webInterface.h"

#include "modules/pwnagotchi/pwnagotchi.h"

#ifdef ARDUINO_USB_MODE
#include "core/massStorage.h"
#endif

StartupApp::StartupApp() {
#ifndef LITE_VERSION
    _startupApps["Brucegotchi"] = []() { brucegotchi_start(); };
#endif
    _startupApps["Clock"] = []() { runClockLoop(); };
#if defined(ARDUINO_USB_MODE) && !defined(USE_SD_MMC)
    _startupApps["Mass Storage"] = []() { MassStorage(); };
#endif
    _startupApps["WebUI"] = []() { startWebUi(); };
}

bool StartupApp::startApp(const String &appName) {
    auto it = _startupApps.find(appName);

    // Check if the app exists in our map
    if (it == _startupApps.end()) {
        Serial.println("Invalid startup app: " + appName);
        return false;
    }

    it->second(); // Execute the lambda function for the selected app

    return true;
}

std::vector<String> StartupApp::getAppNames() const {
    std::vector<String> keys;
    for (const auto &pair : _startupApps) { keys.push_back(pair.first); }
    return keys;
}
