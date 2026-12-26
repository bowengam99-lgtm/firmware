#include "HomeMenu.h"

#if defined(WATCH_HOME)
#include "core/display.h"
#include "modules/watchhome/watchhome.h"

void HomeMenu::optionsMenu() { watchHomeShow(); }

void HomeMenu::drawIcon(float scale) {
    clearIconArea();
    int s = scale * 30;
    int cx = iconCenterX, cy = iconCenterY;
    uint16_t c = bruceConfig.priColor;
    tft.drawTriangle(cx - s, cy - s / 10, cx, cy - s, cx + s, cy - s / 10, c); // roof
    tft.drawRect(cx - 7 * s / 10, cy - s / 10, 14 * s / 10, s, c);              // walls
    tft.drawRect(cx - s / 5, cy + 3 * s / 10, 2 * s / 5, 6 * s / 10, c);        // door
}

#endif // WATCH_HOME
