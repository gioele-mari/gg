#include "AppsMenu.h"

#include "core/display.h"
#include "core/utils.h"
#include "modules/apps/calculator.h"
#include "modules/apps/catalog.h"
#include "modules/apps/puzzle15.h"
#include "modules/apps/trains.h"

void AppsMenu::optionsMenu() {
    options = {
        {"Calcolatrice", calculatorApp},
        {"Gioco del 15", puzzle15App  },
        {"Treni",        trainsApp    },
        {"Catalogo",     catalogApp   },
    };

    addOptionToMainMenu();
    loopOptions(options, MENU_TYPE_SUBMENU, "Apps");
}

void AppsMenu::drawIcon(float scale) {
    clearIconArea();

    // Four tiles, like an app launcher
    int side = scale * 22;
    int gap = scale * 6;
    for (int row = 0; row < 2; row++) {
        for (int col = 0; col < 2; col++) {
            int x = iconCenterX - side - gap / 2 + col * (side + gap);
            int y = iconCenterY - side - gap / 2 + row * (side + gap);
            if (row == 1 && col == 1) tft.fillRoundRect(x, y, side, side, 3, bruceConfig.priColor);
            else tft.drawRoundRect(x, y, side, side, 3, bruceConfig.priColor);
        }
    }
}
