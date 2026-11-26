#include "touch_cal.h"
#include "core/display.h"
#include "core/utils.h"
#include "hal/inputs/touch.h"
#include <Preferences.h>

namespace {

constexpr int PANEL = 240;
constexpr int POINTS = 5;
constexpr uint32_t RELEASE_MS = 80;       // a shorter gap is the finger flickering, not a release
constexpr uint32_t GHOST_HOLD_MS = 1500;  // a touch this long and this still may be a phantom
constexpr uint32_t GHOST_FORGET_MS = 2000;
constexpr uint32_t TARGET_TIMEOUT_MS = 20000;
constexpr float MAX_ERROR_PX = 18.0f;

// corrected = a * raw + b, on the unrotated sensor coordinates
struct Calibration {
    float ax = 1, bx = 0, ay = 1, by = 0;
};

Calibration calibration;
bool loaded = false;
bool stored = false; // a calibration exists in NVS
volatile bool calibrating = false; // the input task must leave the sensor alone meanwhile

void load() {
    loaded = true;
    Preferences prefs;
    if (!prefs.begin("watchtouch", true)) return; // never calibrated
    stored = prefs.getBool("ok", false);
    if (stored) {
        calibration.ax = prefs.getFloat("ax", 1);
        calibration.bx = prefs.getFloat("bx", 0);
        calibration.ay = prefs.getFloat("ay", 1);
        calibration.by = prefs.getFloat("by", 0);
    }
    prefs.end();
}

void save() {
    Preferences prefs;
    if (!prefs.begin("watchtouch", false)) return;
    prefs.putFloat("ax", calibration.ax);
    prefs.putFloat("bx", calibration.bx);
    prefs.putFloat("ay", calibration.ay);
    prefs.putFloat("by", calibration.by);
    prefs.putBool("ok", true);
    prefs.end();
    stored = true;
}

// Same swap and mirror as hal_touch_read()
void rawToScreen(const DeviceTouch &cfg, int &x, int &y) {
    uint8_t r = bruceConfigPins.rotation & 0x03;
    if (cfg.SwapXY[r]) {
        int t = x;
        x = y;
        y = t;
    }
    if (cfg.MirrorX[r]) x = PANEL - x;
    if (cfg.MirrorY[r]) y = PANEL - y;
}

void screenToRaw(const DeviceTouch &cfg, int &x, int &y) {
    uint8_t r = bruceConfigPins.rotation & 0x03;
    if (cfg.MirrorX[r]) x = PANEL - x;
    if (cfg.MirrorY[r]) y = PANEL - y;
    if (cfg.SwapXY[r]) {
        int t = x;
        x = y;
        y = t;
    }
}

// Raw read that hides a phantom: a spot that never moves, seen mostly while charging over USB
bool readFiltered(int &x, int &y) {
    static int anchorX = -100, anchorY = -100, ghostX = -100, ghostY = -100;
    static uint32_t anchorSince = 0, lastAny = 0;

    BruceTouchPoint raw;
    if (!hal_touch_read_raw(raw)) {
        if (millis() - lastAny > GHOST_FORGET_MS) ghostX = ghostY = -100;
        if (millis() - lastAny > RELEASE_MS) anchorX = anchorY = -100;
        return false;
    }
    lastAny = millis();
    x = raw.x;
    y = raw.y;
    if (abs(x - ghostX) <= 6 && abs(y - ghostY) <= 6) return false;
    if (abs(x - anchorX) > 4 || abs(y - anchorY) > 4) {
        anchorX = x;
        anchorY = y;
        anchorSince = millis();
    }
    // A real finger held for a menu long press must not be taken for a phantom
    if (!LongPress && millis() - anchorSince > GHOST_HOLD_MS) {
        ghostX = x;
        ghostY = y;
        return false;
    }
    return true;
}

// Least squares line through the samples of one axis
bool fitAxis(const float *raw, const float *ideal, float &a, float &b) {
    float sr = 0, si = 0, srr = 0, sri = 0;
    for (int i = 0; i < POINTS; i++) {
        sr += raw[i];
        si += ideal[i];
        srr += raw[i] * raw[i];
        sri += raw[i] * ideal[i];
    }
    float den = POINTS * srr - sr * sr;
    if (fabsf(den) < 1.0f) return false;
    a = (POINTS * sri - sr * si) / den;
    b = (si - a * sr) / POINTS;
    if (a < 0.6f || a > 1.6f) return false;
    for (int i = 0; i < POINTS; i++)
        if (fabsf(a * raw[i] + b - ideal[i]) > MAX_ERROR_PX) return false; // one tap missed its target
    return true;
}

void drawTarget(int x, int y, int index, bool done) {
    tft.fillScreen(bruceConfig.bgColor);
    tft.setTextSize(FM);
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.drawCentreString("Calibrazione", PANEL / 2, 70, 1);
    tft.setTextSize(FP);
    tft.drawCentreString("Tocca il centro della croce", PANEL / 2, 160, 1);
    tft.drawCentreString(String(index + 1) + " / " + String(POINTS), PANEL / 2, 176, 1);
    uint16_t color = done ? TFT_GREEN : bruceConfig.priColor;
    tft.drawCircle(x, y, 14, color);
    tft.drawCircle(x, y, 7, color);
    tft.drawFastHLine(x - 20, y, 41, color);
    tft.drawFastVLine(x, y - 20, 41, color);
}

void waitRelease() {
    int x, y;
    uint32_t lastSeen = millis(), start = millis();
    while (millis() - lastSeen < 200 && millis() - start < 5000) {
        if (readFiltered(x, y)) lastSeen = millis();
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}

// Average of the first 300 ms of the next touch
bool sampleTouch(float &x, float &y) {
    int tx, ty;
    uint32_t start = millis();
    while (!readFiltered(tx, ty)) {
        if (millis() - start > TARGET_TIMEOUT_MS || check(EscPress)) return false;
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
    long sumX = tx, sumY = ty;
    int count = 1;
    uint32_t touched = millis();
    while (millis() - touched < 300) {
        vTaskDelay(10 / portTICK_PERIOD_MS);
        if (readFiltered(tx, ty)) {
            sumX += tx;
            sumY += ty;
            count++;
        }
    }
    x = (float)sumX / count;
    y = (float)sumY / count;
    return true;
}

} // namespace

bool watchTouchRead(const DeviceTouch &cfg, BruceTouchPoint &out) {
    static bool down = false;
    static uint32_t lastSeen = 0, lastReport = 0;
    if (calibrating) {
        down = true; // the finger of the last target must be lifted before it counts again
        lastSeen = millis();
        return false;
    }
    if (!loaded) load();

    int x, y;
    if (!readFiltered(x, y)) {
        if (millis() - lastSeen > RELEASE_MS) down = false;
        return false;
    }
    lastSeen = millis();
    // One event per tap, so holding a key does not type it twice
    if (down && !(LongPress && millis() - lastReport > 200)) return false;
    down = true;
    lastReport = millis();

    x = constrain((int)lroundf(calibration.ax * x + calibration.bx), 0, PANEL - 1);
    y = constrain((int)lroundf(calibration.ay * y + calibration.by), 0, PANEL - 1);
    rawToScreen(cfg, x, y);
    out.x = constrain(x, 0, PANEL - 1);
    out.y = constrain(y, 0, PANEL - 1);
    out.pressed = true;
    return true;
}

void calibrateWatchTouch() {
    // Orientation maps of this board, needed to turn the targets into sensor coordinates
    extern DeviceTouch watchTouchConfig();
    const DeviceTouch cfg = watchTouchConfig();
    const int TX[POINTS] = {30, 210, 30, 210, 120};
    const int TY[POINTS] = {30, 30, 210, 210, 120};

    calibrating = true;
    vTaskDelay(50 / portTICK_PERIOD_MS);
    EscPress = false;
    bool saved = false, cancelled = false;

    for (int attempt = 0; attempt < 3 && !saved && !cancelled; attempt++) {
        float rawX[POINTS], rawY[POINTS], idealX[POINTS], idealY[POINTS];
        for (int i = 0; i < POINTS; i++) {
            drawTarget(TX[i], TY[i], i, false);
            waitRelease();
            if (!sampleTouch(rawX[i], rawY[i])) {
                cancelled = true;
                break;
            }
            int x = TX[i], y = TY[i];
            screenToRaw(cfg, x, y);
            idealX[i] = x;
            idealY[i] = y;
            drawTarget(TX[i], TY[i], i, true);
            vTaskDelay(250 / portTICK_PERIOD_MS);
        }
        if (cancelled) break;

        Calibration result;
        if (fitAxis(rawX, idealX, result.ax, result.bx) && fitAxis(rawY, idealY, result.ay, result.by)) {
            calibration = result;
            loaded = true;
            save();
            saved = true;
            Serial.printf(
                "Touch calibration: x %.3f %.1f, y %.3f %.1f\n", result.ax, result.bx, result.ay, result.by
            );
        } else {
            displayError("Imprecisa, riprova");
            vTaskDelay(1500 / portTICK_PERIOD_MS);
        }
    }

    waitRelease();
    calibrating = false;
    touchPoint.pressed = false;
    PrevPress = false;
    NextPress = false;
    SelPress = false;
    EscPress = false;
    tft.fillScreen(bruceConfig.bgColor);
    if (saved) displaySuccess("Calibrazione salvata");
    else displayWarning("Calibrazione invariata");
    vTaskDelay(1200 / portTICK_PERIOD_MS);
}

void calibrateWatchTouchIfMissing() {
    if (!loaded) load();
    if (!stored) calibrateWatchTouch(); // if nobody touches the screen it asks again at the next boot
}
