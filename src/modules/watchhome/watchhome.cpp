// Watch home screen for Bruce on the LilyGo T-Watch S3 / S3 Plus.
//  - Lock screen with live clock and a 4-digit PIN keypad
//  - Home screen with live clock, step ring and shortcuts
//  - Fitness screen (steps, distance, kcal, goal, 7-day history) fed by the BMA423 pedometer
//
// NOTE: the PIN is a convenience lock for the touchscreen UI. Anyone with USB/serial
// access or the ability to reflash the watch can bypass it - it is not encryption.

#include "watchhome.h"

#if defined(WATCH_HOME)

#include "core/display.h"
#include "core/utils.h"
#include <Preferences.h>
#include <SensorBMA423.hpp>
#include <globals.h>
#include <mbedtls/sha256.h>
#include <time.h>

// ------------------------------- tunables -----------------------------------
static const uint32_t LOCK_AFTER_MS = 30000;  // idle time on the home screen before re-locking
static const uint32_t PAD_TIMEOUT_MS = 12000; // keypad closes if untouched
static const uint8_t MAX_TRIES = 5;           // wrong PINs before a lockout
static const uint32_t LOCKOUT_MS = 30000;
static const uint32_t DEFAULT_GOAL = 8000;    // daily steps
static const float STRIDE_M = 0.74f;          // metres per step (rough)
static const float KCAL_PER_STEP = 0.04f;     // kcal per step (rough)
static const uint16_t C_DIM = 0x39E7;
static const uint16_t C_GOOD = 0x07E0;
static const uint16_t C_BAD = 0xF800;

// -------------------------------- state -------------------------------------
static Preferences prefs;
static SensorBMA423 accel;
static bool pedoOk = false;
static uint32_t stepsToday = 0, lastHw = 0, lastDay = 0, goal = DEFAULT_GOAL;
static uint32_t hist[7] = {0}; // hist[0] = today, hist[1] = yesterday, ...
static uint32_t lastSaveMs = 0;
static const char *DOW[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// ------------------------------ small helpers --------------------------------
// Takes over raw taps while a watch-home screen is on, and restores Bruce's zone-based input after.
struct TouchScope {
    bool prev;
    TouchScope() {
        prev = touchZoneOutsideFooterEnabled;
        touchZoneOutsideFooterEnabled = false;
        touchPoint.Clear();
    }
    ~TouchScope() {
        touchZoneOutsideFooterEnabled = prev;
        touchPoint.Clear();
        AnyKeyPress = SelPress = EscPress = NextPress = PrevPress = UpPress = DownPress = false;
        tft.fillScreen(bruceConfig.bgColor);
    }
};

static bool getTap(int &x, int &y) {
    if (!touchPoint.pressed) return false;
    x = touchPoint.x;
    y = touchPoint.y;
    touchPoint.Clear();
    AnyKeyPress = SelPress = EscPress = NextPress = PrevPress = UpPress = DownPress = false;
    previousMillis = millis();
    return true;
}

static bool hit(int tx, int ty, int x, int y, int w, int h) {
    return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

static void txt(const char *s, int x, int y, uint8_t size, uint16_t fg, bool center = false) {
    tft.setTextSize(size);
    tft.setTextColor(fg, bruceConfig.bgColor);
    if (center) tft.drawCentreString(s, x, y, 1);
    else tft.drawString(s, x, y, 1);
}

static void button(int x, int y, int w, int h, const char *label, uint16_t col, uint8_t size = 2) {
    tft.fillRoundRect(x, y, w, h, 6, bruceConfig.bgColor);
    tft.drawRoundRect(x, y, w, h, 6, col);
    txt(label, x + w / 2, y + (h - 8 * size) / 2, size, col, true);
}

static struct tm nowTm() {
    time_t n = time(nullptr);
    struct tm t;
    localtime_r(&n, &t);
    return t;
}

static void fmtClock(const struct tm &t, char *hm, char *ss) {
    int h = t.tm_hour;
    const char *ap = "";
    if (!bruceConfig.clock24hr) {
        ap = h >= 12 ? "PM" : "AM";
        h %= 12;
        if (h == 0) h = 12;
        snprintf(hm, 8, "%d:%02d", h, t.tm_min);
    } else {
        snprintf(hm, 8, "%02d:%02d", h, t.tm_min);
    }
    snprintf(ss, 8, "%02d %s", t.tm_sec, ap);
}

static void flashMsg(const char *msg, uint16_t col) {
    tft.fillScreen(bruceConfig.bgColor);
    txt(msg, tft.width() / 2, tft.height() / 2 - 8, 2, col, true);
    delay(900);
}

// -------------------------------- PIN storage ---------------------------------
static void hashPin(const String &pin, uint32_t salt, uint8_t out[32]) {
    String s = String(salt) + ":" + pin;
    mbedtls_sha256((const unsigned char *)s.c_str(), s.length(), out, 0);
}
static bool hasPin() { return prefs.isKey("pinh"); }
static void storePin(const String &pin) {
    uint32_t salt = esp_random();
    uint8_t h[32];
    hashPin(pin, salt, h);
    prefs.putUInt("salt", salt);
    prefs.putBytes("pinh", h, 32);
}
static bool checkPin(const String &pin) {
    uint8_t h[32], stored[32];
    hashPin(pin, prefs.getUInt("salt", 0), h);
    if (prefs.getBytes("pinh", stored, 32) != 32) return false;
    return memcmp(h, stored, 32) == 0;
}

// -------------------------------- fitness logic --------------------------------
static void fitSave() {
    prefs.putUInt("steps", stepsToday);
    prefs.putUInt("day", lastDay);
    prefs.putUInt("goal", goal);
    prefs.putBytes("hist", hist, sizeof(hist));
    lastSaveMs = millis();
}

// Poll the pedometer, roll the day over when the date changes, save about once a minute.
static void fitTick() {
    static uint32_t lastTickMs = 0;
    if (lastTickMs && millis() - lastTickMs < 500) return; // don't hammer I2C
    lastTickMs = millis();
    uint32_t dn = (uint32_t)(time(nullptr) / 86400);
    if (lastDay == 0) lastDay = dn;
    if (dn > lastDay) { // new day: shift history (up to 7 days)
        uint32_t shift = min<uint32_t>(dn - lastDay, 7);
        for (int i = 6; i >= 0; i--) hist[i] = (i >= (int)shift) ? hist[i - shift] : 0;
        stepsToday = 0;
        lastDay = dn;
    } else if (dn < lastDay) {
        lastDay = dn; // clock was set backwards; keep today's count
    }
    if (pedoOk) {
        uint32_t hw = accel.getStepCount();
        stepsToday += (hw >= lastHw) ? (hw - lastHw) : hw; // hw < lastHw means the sensor reset
        lastHw = hw;
    }
    hist[0] = stepsToday;
    if (millis() - lastSaveMs > 60000) fitSave();
}

// ---------------------------------- keypad -----------------------------------
// Returns the 4 digits entered, or "" if cancelled / timed out.
static String enterPin(const char *title, bool allowCancel) {
    const int W = tft.width();
    const int kw = 70, kh = 38, gx = 8, gy = 4, y0 = 70;
    const int x0 = (W - (3 * kw + 2 * gx)) / 2;
    const char *keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "<", "0", "X"};
    String e;

    auto dots = [&]() {
        for (int i = 0; i < 4; i++) {
            int cx = W / 2 + (int)((i - 1.5f) * 30);
            tft.fillCircle(cx, 46, 9, bruceConfig.bgColor);
            if (i < (int)e.length()) tft.fillCircle(cx, 46, 8, bruceConfig.priColor);
            else tft.drawCircle(cx, 46, 8, C_DIM);
        }
    };
    tft.fillScreen(bruceConfig.bgColor);
    txt(title, W / 2, 8, 2, bruceConfig.priColor, true);
    dots();
    for (int i = 0; i < 12; i++) {
        if (i == 11 && !allowCancel) continue;
        button(x0 + (i % 3) * (kw + gx), y0 + (i / 3) * (kh + gy), kw, kh, keys[i], bruceConfig.priColor);
    }

    uint32_t last = millis();
    while (true) {
        if (millis() - last > PAD_TIMEOUT_MS) return "";
        int tx, ty;
        if (getTap(tx, ty)) {
            last = millis();
            for (int i = 0; i < 12; i++) {
                if (i == 11 && !allowCancel) continue;
                if (!hit(tx, ty, x0 + (i % 3) * (kw + gx), y0 + (i / 3) * (kh + gy), kw, kh)) continue;
                if (i == 11) return "";
                if (i == 9) {
                    if (e.length()) e.remove(e.length() - 1);
                } else if (e.length() < 4) {
                    e += keys[i];
                }
                dots();
                if (e.length() == 4) {
                    delay(150);
                    return e;
                }
                break;
            }
        }
        delay(15);
    }
}

static bool createPin(bool cancelable) {
    while (true) {
        String a = enterPin("New PIN", cancelable);
        if (a.length() != 4) {
            if (cancelable) return false;
            continue; // first-run: must set a PIN
        }
        String b = enterPin("Confirm PIN", cancelable);
        if (b == a) {
            storePin(a);
            flashMsg("PIN saved", C_GOOD);
            return true;
        }
        if (b.length() == 4) flashMsg("PINs differ", C_BAD);
        else if (cancelable) return false;
    }
}

// --------------------------------- lock screen ---------------------------------
static void lockout() {
    uint32_t start = millis();
    int shown = -1;
    tft.fillScreen(bruceConfig.bgColor);
    txt("Too many tries", tft.width() / 2, 70, 2, C_BAD, true);
    while (millis() - start < LOCKOUT_MS) {
        int left = (LOCKOUT_MS - (millis() - start)) / 1000 + 1;
        if (left != shown) {
            shown = left;
            char b[24];
            snprintf(b, sizeof(b), "Wait %2ds", left);
            txt(b, tft.width() / 2, 110, 3, bruceConfig.priColor, true);
        }
        int tx, ty;
        getTap(tx, ty); // swallow taps
        delay(50);
    }
}

static void runLock() {
    const int W = tft.width();
    uint8_t tries = 0;
    while (true) {
        tft.fillScreen(bruceConfig.bgColor);
        txt("tap to unlock", W / 2, 214, 1, C_DIM, true);
        int lastSec = -1, lastMin = -1, shownDay = -1;
        bool openPad = false;
        while (!openPad) {
            if (!isScreenOff) {
                struct tm t = nowTm();
                if (t.tm_sec != lastSec) {
                    lastSec = t.tm_sec;
                    char hm[8], ss[8];
                    fmtClock(t, hm, ss);
                    if (t.tm_min != lastMin) {
                        lastMin = t.tm_min;
                        tft.fillRect(0, 44, W, 48, bruceConfig.bgColor);
                        txt(hm, W / 2, 46, 6, bruceConfig.priColor, true);
                    }
                    txt(ss, W / 2, 106, 3, bruceConfig.secColor, true);
                    if (t.tm_mday != shownDay) {
                        shownDay = t.tm_mday;
                        char d[24];
                        snprintf(d, sizeof(d), "%s %d %s", DOW[t.tm_wday], t.tm_mday, MON[t.tm_mon]);
                        tft.fillRect(0, 148, W, 18, bruceConfig.bgColor);
                        txt(d, W / 2, 150, 2, bruceConfig.priColor, true);
                    }
                    fitTick();
                }
            }
            int tx, ty;
            if (getTap(tx, ty)) openPad = true;
            delay(25);
        }
        String p = enterPin("Enter PIN", true);
        if (p.length() != 4) continue;
        if (checkPin(p)) return;
        flashMsg("Wrong PIN", C_BAD);
        if (++tries >= MAX_TRIES) {
            lockout();
            tries = 0;
        }
    }
}

// -------------------------------- fitness screen --------------------------------
static void runFit() {
    const int W = tft.width();
    const int bx = 17, bw = 26, bgap = 4, bTop = 176, bH = 36;
    bool redraw = true;
    uint32_t lastSteps = UINT32_MAX, lastGoal = 0;
    while (true) {
        if (redraw) {
            tft.fillScreen(bruceConfig.bgColor);
            button(4, 4, 44, 26, "<", bruceConfig.priColor);
            txt("Fitness", W / 2, 10, 2, bruceConfig.priColor, true);
            button(20, 142, 44, 28, "-", bruceConfig.priColor);
            button(W - 64, 142, 44, 28, "+", bruceConfig.priColor);
            lastSteps = UINT32_MAX;
            redraw = false;
        }
        fitTick();
        if (stepsToday != lastSteps || goal != lastGoal) {
            lastSteps = stepsToday;
            lastGoal = goal;
            char b[32];
            tft.fillRect(0, 36, W, 100, bruceConfig.bgColor);
            snprintf(b, sizeof(b), "%u", (unsigned)stepsToday);
            txt(b, W / 2, 38, 5, bruceConfig.priColor, true);
            txt(pedoOk ? "steps today" : "no step sensor", W / 2, 80, 1, pedoOk ? C_DIM : C_BAD, true);
            int pct = goal ? min<uint32_t>(100, stepsToday * 100 / goal) : 0;
            tft.drawRoundRect(20, 94, W - 40, 12, 4, C_DIM);
            if (pct > 0)
                tft.fillRoundRect(21, 95, (W - 42) * pct / 100, 10, 3, pct >= 100 ? C_GOOD : bruceConfig.priColor);
            snprintf(b, sizeof(b), "%.2f km", stepsToday * STRIDE_M / 1000.0f);
            txt(b, 20, 116, 2, bruceConfig.secColor);
            snprintf(b, sizeof(b), "%.0f kcal", stepsToday * KCAL_PER_STEP);
            tft.setTextSize(2);
            txt(b, W - 20 - tft.textWidth(b, 1), 116, 2, bruceConfig.secColor);
            tft.fillRect(66, 142, W - 132, 28, bruceConfig.bgColor);
            snprintf(b, sizeof(b), "%u", (unsigned)goal);
            txt(b, W / 2, 148, 2, bruceConfig.priColor, true);
            txt("goal", W / 2, 134, 1, C_DIM, true);

            uint32_t mx = max<uint32_t>(goal, 1);
            for (int i = 0; i < 7; i++) mx = max(mx, hist[i]);
            uint32_t dn = lastDay;
            for (int i = 0; i < 7; i++) { // i = 0 is today, drawn at the right
                int x = bx + (6 - i) * (bw + bgap);
                int h = hist[i] * bH / mx;
                tft.fillRect(x, bTop, bw, bH, bruceConfig.bgColor);
                tft.fillRect(x, bTop + bH - h, bw, max(h, 1), hist[i] >= goal ? C_GOOD : bruceConfig.priColor);
                char l[2] = {"SMTWTFS"[(dn + 4 - i + 70) % 7], 0};
                txt(l, x + bw / 2 - 3, bTop + bH + 6, 1, i == 0 ? bruceConfig.priColor : C_DIM);
            }
        }
        int tx, ty;
        if (getTap(tx, ty)) {
            if (hit(tx, ty, 0, 0, 56, 34)) return;
            if (hit(tx, ty, 20, 142, 44, 28) && goal > 1000) { goal -= 500; fitSave(); }
            if (hit(tx, ty, W - 64, 142, 44, 28) && goal < 50000) { goal += 500; fitSave(); }
        }
        delay(30);
    }
}

// ---------------------------------- home screen ----------------------------------
static void drawRing(int cx, int cy, int pct) {
    tft.drawArc(cx, cy, 48, 38, 0, 360, C_DIM, bruceConfig.bgColor);
    if (pct <= 0) return;
    uint16_t col = pct >= 100 ? C_GOOD : bruceConfig.priColor;
    int a1 = 180 + pct * 360 / 100; // start at 12 o'clock (TFT_eSPI angle 180), clockwise
    if (a1 <= 360) {
        tft.drawArc(cx, cy, 48, 38, 180, a1, col, bruceConfig.bgColor);
    } else {
        tft.drawArc(cx, cy, 48, 38, 180, 360, col, bruceConfig.bgColor);
        tft.drawArc(cx, cy, 48, 38, 0, a1 - 360, col, bruceConfig.bgColor);
    }
}

static void changePin() {
    String cur = enterPin("Current PIN", true);
    if (cur.length() != 4) return;
    if (!checkPin(cur)) { flashMsg("Wrong PIN", C_BAD); return; }
    createPin(true);
}

static void runHome() {
    const int W = tft.width();
    const int rx = 62, ry = 164, bx = 124, bw = 108, bh = 30;
    const int by[4] = {98, 132, 166, 200};
    const char *labels[4] = {"Fitness", "Lock", "Apps", "Change PIN"};
    bool redraw = true;
    int lastSec = -1, lastMin = -1, shownDay = -1, lastPct = -1;
    uint32_t lastSteps = UINT32_MAX, lastBatMs = 0;

    while (true) {
        if (redraw) {
            tft.fillScreen(bruceConfig.bgColor);
            for (int i = 0; i < 4; i++) button(bx, by[i], bw, bh, labels[i], bruceConfig.priColor, i == 3 ? 1 : 2);
            lastSec = lastMin = shownDay = lastPct = -1;
            lastSteps = UINT32_MAX;
            lastBatMs = 0;
            redraw = false;
        }
        if (!isScreenOff) {
            struct tm t = nowTm();
            if (t.tm_sec != lastSec) {
                lastSec = t.tm_sec;
                fitTick();
                char hm[8], ss[8];
                fmtClock(t, hm, ss);
                if (t.tm_min != lastMin) {
                    lastMin = t.tm_min;
                    tft.fillRect(0, 22, W - 34, 40, bruceConfig.bgColor);
                    txt(hm, (W - 34) / 2, 22, 5, bruceConfig.priColor, true);
                }
                txt(ss, W - 32, 46, 1, bruceConfig.secColor);
                if (t.tm_mday != shownDay) {
                    shownDay = t.tm_mday;
                    char d[24];
                    snprintf(d, sizeof(d), "%s %d %s", DOW[t.tm_wday], t.tm_mday, MON[t.tm_mon]);
                    tft.fillRect(0, 68, W, 18, bruceConfig.bgColor);
                    txt(d, W / 2, 68, 2, bruceConfig.secColor, true);
                }
            }
            if (millis() - lastBatMs > 30000 || lastBatMs == 0) {
                lastBatMs = millis();
                char b[12];
                snprintf(b, sizeof(b), "%3d%%", getBattery());
                txt(b, W - 30, 4, 1, bruceConfig.priColor);
            }
            int pct = goal ? min<uint32_t>(100, stepsToday * 100 / goal) : 0;
            if (pct != lastPct) {
                lastPct = pct;
                drawRing(rx, ry, pct);
            }
            if (stepsToday != lastSteps) {
                lastSteps = stepsToday;
                char b[16];
                snprintf(b, sizeof(b), "%u", (unsigned)stepsToday);
                tft.fillRect(rx - 34, ry - 14, 68, 34, bruceConfig.bgColor);
                txt(b, rx, ry - 12, 2, bruceConfig.priColor, true);
                txt("steps", rx, ry + 8, 1, C_DIM, true);
            }
        }
        int tx, ty;
        if (getTap(tx, ty)) {
            if (hit(tx, ty, bx, by[0], bw, bh)) { runFit(); redraw = true; }
            else if (hit(tx, ty, bx, by[1], bw, bh)) { runLock(); redraw = true; }
            else if (hit(tx, ty, bx, by[2], bw, bh)) { fitSave(); return; } // Apps -> Bruce main menu
            else if (hit(tx, ty, bx, by[3], bw, bh)) { changePin(); redraw = true; }
        }
        if (millis() - previousMillis > LOCK_AFTER_MS) { // idle: re-lock
            runLock();
            previousMillis = millis();
            redraw = true;
        }
        delay(25);
    }
}

// ---------------------------------- public API ----------------------------------
void watchHomeInit() {
    prefs.begin("watchhome", false);
    stepsToday = prefs.getUInt("steps", 0);
    lastDay = prefs.getUInt("day", 0);
    goal = prefs.getUInt("goal", DEFAULT_GOAL);
    if (prefs.getBytes("hist", hist, sizeof(hist)) != sizeof(hist)) memset(hist, 0, sizeof(hist));

    // BMA423 sits on the system I2C bus (Wire) that interface.cpp already started on pins 10/11.
    pedoOk = accel.begin(Wire, BMA4XX_I2C_ADDR_SDO_HIGH) || accel.begin(Wire, BMA4XX_I2C_ADDR_SDO_LOW);
    if (pedoOk) {
        pedoOk = accel.configAccelerometer(
                     OperationMode::NORMAL, AccelFullScaleRange::FS_2G, 100.0f, AccelBandwidth::OSR2_AVG2,
                     AccelPerfMode::CIC_AVG_MODE
                 ) &&
                 accel.enableStepCounter(true, 1, true); // counter restarts at 0 on every boot
    }
    lastHw = 0;
    Serial.printf("[watchhome] pedometer %s, PIN %s\n", pedoOk ? "ok" : "NOT FOUND", hasPin() ? "set" : "not set");
}

void watchHomeBoot() {
    TouchScope scope;
    if (!hasPin()) createPin(false); // first run: force the user to pick a PIN
    else runLock();
    runHome();
}

void watchHomeShow() {
    TouchScope scope;
    runHome();
}

#endif // WATCH_HOME
