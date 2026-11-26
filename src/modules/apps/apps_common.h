#pragma once
#include "core/display.h"
#include <globals.h>

// Touch handling shared by the apps that hit-test raw taps (calculator, 15 puzzle).
// The TouchFooter band (PREV/SEL/NEXT) keeps working while this object is alive.
class RawTouchScope {
public:
    RawTouchScope() : _previous(touchZoneOutsideFooterEnabled) {
        touchZoneOutsideFooterEnabled = false;
        touchPoint.pressed = false;
        PrevPress = false;
        NextPress = false;
        SelPress = false;
        EscPress = false;
    }
    ~RawTouchScope() {
        touchZoneOutsideFooterEnabled = _previous;
        touchPoint.pressed = false;
    }

private:
    bool _previous;
};

// True when a new tap landed above the footer
inline bool takeTap(int &x, int &y) {
    if (!touchPoint.pressed) return false;
    x = touchPoint.x;
    y = touchPoint.y;
    touchPoint.pressed = false;
    return y < tftHeight;
}

// Button in the Bruce look: outlined, inverted when selected
inline void drawAppButton(int x, int y, int w, int h, const String &label, bool selected) {
    uint16_t bg = selected ? bruceConfig.priColor : bruceConfig.bgColor;
    uint16_t fg = selected ? bruceConfig.bgColor : bruceConfig.priColor;
    tft.fillRoundRect(x + 1, y + 1, w - 2, h - 2, 4, bg);
    tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 4, bruceConfig.priColor);
    tft.setTextSize(FM);
    tft.setTextColor(fg, bg);
    tft.drawCentreString(label, x + w / 2, y + (h - LH * FM) / 2, 1);
}
