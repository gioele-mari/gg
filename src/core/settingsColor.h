#pragma once

#include <Arduino.h>

struct ColorMapping {
    const char *name;
    uint16_t priColor;
    uint16_t secColor;
    uint16_t bgColor;
};

constexpr int UI_COLOR_COUNT = 12;

constexpr ColorMapping UI_COLORS[UI_COLOR_COUNT] = {
    {"Default",    DEFAULT_PRICOLOR, DEFAULT_SECCOLOR, TFT_BLACK},
    {"White",      TFT_WHITE,        TFT_LIGHTGREY,    TFT_BLACK},
    {"Red",        TFT_RED,          TFT_MAROON,       TFT_BLACK},
    {"Orange",     TFT_ORANGE,       TFT_BROWN,        TFT_BLACK},
    {"Yellow",     TFT_YELLOW,       TFT_GOLD,         TFT_BLACK},
    {"Lime Green", TFT_GREENYELLOW,  TFT_DARKGREEN,    TFT_BLACK},
    {"Green",      TFT_GREEN,        TFT_DARKGREEN,    TFT_BLACK},
    {"Cyan",       TFT_CYAN,         TFT_DARKCYAN,     TFT_BLACK},
    {"Blue",       TFT_BLUE,         TFT_NAVY,         TFT_BLACK},
    {"Magenta",    TFT_MAGENTA,      TFT_PURPLE,       TFT_BLACK},
    {"Pink",       TFT_PINK,         TFT_MAROON,       TFT_BLACK},
    {"Black",      TFT_BLACK,        TFT_DARKGREY,     TFT_WHITE}
};
