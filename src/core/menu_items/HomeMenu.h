#ifndef __HOME_MENU_H__
#define __HOME_MENU_H__

#include <MenuItemInterface.h>

// Main-menu entry that opens the watch home screen (clock, PIN lock, fitness).
class HomeMenu : public MenuItemInterface {
public:
    HomeMenu() : MenuItemInterface("Home") {}

    void optionsMenu(void);
    void drawIcon(float scale);
    bool hasTheme() { return false; }
    const String &themePath() override {
        static const String none;
        return none;
    }
};

#endif
