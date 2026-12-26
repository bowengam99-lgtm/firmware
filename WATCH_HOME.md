# Bruce + Watch Home (LilyGo T-Watch S3 / S3 Plus)

Adds to Bruce on the T-Watch S3 / S3 Plus:

- **Lock screen** - live clock and date, tap to open a 4-digit PIN keypad. 5 wrong PINs = 30 s lockout.
- **Home screen** - live clock with seconds, date, battery, step-goal ring, shortcuts to Fitness / Lock / Apps / Change PIN.
- **Fitness tracker** - steps from the BMA423 hardware pedometer, distance, kcal, adjustable daily goal, 7-day history.
- A **Home** entry at the top of Bruce's main menu to get back to the home screen. **Apps** opens the normal Bruce menu.

First boot asks you to create a PIN. The screen auto-locks after 30 s idle on the home screen.

## Flash it

**Option A - web flasher (easiest).** Push this repo to GitHub, set *Settings -> Pages -> Source: GitHub Actions*,
and run the *Build T-Watch S3 firmware + web flasher* workflow. Open the Pages URL in desktop Chrome/Edge,
plug the watch in, click **Install**.

**Option B - one command.** With the watch plugged in:

    python tools/watch/flash_watch.py --build

It installs PlatformIO/esptool if needed, builds `lilygo-t-watch-s3`, finds the port and flashes.
To flash a binary built elsewhere (e.g. the CI artifact): `python tools/watch/flash_watch.py --bin Bruce-lilygo-t-watch-s3.bin`.

If the watch is not detected, switch it off and hold the crown/boot button while plugging in USB.

## Notes and limits

- The PIN is a touchscreen convenience lock, **not security**: anyone with USB access can reflash the watch.
- Auto-lock runs on the home/lock screens only. It does not lock while you are inside Bruce apps.
- Steps are read from the sensor while the home/lock/fitness screens are open; the sensor keeps counting in
  the background and is caught up next time. The counter restarts at 0 on every boot.
- Time comes from the watch RTC. Set it in Bruce (Config -> Clock, or sync over WiFi) or the clock will be wrong.
- Flashing resets the PIN and step history (NVS); Bruce's own settings are kept.
- Code: `src/modules/watchhome/`, `src/core/menu_items/HomeMenu.*`, hooks in `main.cpp` / `main_menu.*`,
  enabled by `-DWATCH_HOME=1` in `boards/lilygo-t-watch-s3/lilygo-t-watch-s3.ini`.
