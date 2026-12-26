#pragma once
// Watch home screen: live clock, PIN lock screen, fitness tracker.
// Only built when the board defines -DWATCH_HOME=1 (see lilygo-t-watch-s3.ini).

#if defined(WATCH_HOME)
void watchHomeInit();  // once, after setup_gpio(): loads settings, starts the BMA423 step counter
void watchHomeBoot();  // at boot: first-run PIN creation or lock screen, then the home screen
void watchHomeShow();  // home screen without locking (used by the "Home" main menu entry)
#endif
