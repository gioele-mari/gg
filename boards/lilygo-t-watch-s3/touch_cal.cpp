#include "touch_cal.h"
#include "core/display.h"
#include "core/utils.h"
#include "hal/inputs/touch.h"
#include <Preferences.h>

namespace {

constexpr int PANEL = 240;
constexpr int POINTS = 5;
constexpr uint32_t RELEASE_MS = 80;       // a shorter gap is the finger flickering, not a release
constexpr uint32_t REPEAT_DELAY_MS = 600; // a finger held this long starts repeating
constexpr uint32_t REPEAT_EVERY_MS = 250;
constexpr uint32_t GHOST_HOLD_MS = 4000;  // a touch this long and this still may be a phantom
constexpr uint32_t GHOST_FORGET_MS = 2000;
constexpr uint32_t TARGET_TIMEOUT_MS = 20000;
constexpr float MAX_ERROR_PX = 18.0f;

// Full affine map from the sensor to the screen as seen at rotation 0:
//   x = m[0] * rawX + m[1] * rawY + m[2]
//   y = m[3] * rawX + m[4] * rawY + m[5]
// Being measured from real taps, it also covers swapped or mirrored axes.
// The default is the orientation verified on the watch: at rotation 2 the screen matches the sensor.
struct Calibration {
    float m[6] = {-1, 0, PANEL - 1, 0, -1, PANEL - 1};
};

Calibration calibration;
bool loaded = false;
bool stored = false; // a calibration exists in NVS
volatile bool calibrating = false; // the input task must leave the sensor alone meanwhile

// "watchtouch2": values saved by the earlier per-axis calibration are not compatible
void load() {
    loaded = true;
    Preferences prefs;
    if (!prefs.begin("watchtouch2", true)) return; // never calibrated
    Calibration saved;
    stored = prefs.getBytes("m", saved.m, sizeof saved.m) == sizeof saved.m;
    if (stored) calibration = saved;
    prefs.end();
}

void save() {
    Preferences prefs;
    if (!prefs.begin("watchtouch2", false)) return;
    stored = prefs.putBytes("m", calibration.m, sizeof calibration.m) == sizeof calibration.m;
    prefs.end();
}

// Screen coordinates at the current rotation <-> the same spot at rotation 0
void toRotation0(float &x, float &y) {
    float cx = x, cy = y;
    switch (bruceConfigPins.rotation & 0x03) {
        case 1: cx = PANEL - 1 - y, cy = x; break;
        case 2: cx = PANEL - 1 - x, cy = PANEL - 1 - y; break;
        case 3: cx = y, cy = PANEL - 1 - x; break;
    }
    x = cx;
    y = cy;
}

void fromRotation0(float &x, float &y) {
    float sx = x, sy = y;
    switch (bruceConfigPins.rotation & 0x03) {
        case 1: sx = y, sy = PANEL - 1 - x; break;
        case 2: sx = PANEL - 1 - x, sy = PANEL - 1 - y; break;
        case 3: sx = PANEL - 1 - y, sy = x; break;
    }
    x = sx;
    y = sy;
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

float det3(const float a[3][3]) {
    return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
           a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
}

// Least squares plane target = k[0] * rawX + k[1] * rawY + k[2]
bool fitPlane(const float *rawX, const float *rawY, const float *target, float *k) {
    float a[3][3] = {}, b[3] = {};
    for (int i = 0; i < POINTS; i++) {
        const float row[3] = {rawX[i], rawY[i], 1};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) a[r][c] += row[r] * row[c];
            b[r] += row[r] * target[i];
        }
    }
    float det = det3(a);
    if (fabsf(det) < 1.0f) return false;
    for (int column = 0; column < 3; column++) { // Cramer's rule
        float t[3][3];
        memcpy(t, a, sizeof t);
        for (int r = 0; r < 3; r++) t[r][column] = b[r];
        k[column] = det3(t) / det;
    }
    return true;
}

bool fit(const float *rawX, const float *rawY, const float *x, const float *y, Calibration &result) {
    float *m = result.m;
    if (!fitPlane(rawX, rawY, x, m) || !fitPlane(rawX, rawY, y, m + 3)) return false;
    // A plausible panel has a scale close to 1; a collapsed or wild map means wrong taps
    float area = fabsf(m[0] * m[4] - m[1] * m[3]);
    if (area < 0.4f || area > 2.5f) return false;
    for (int i = 0; i < POINTS; i++) {
        float dx = m[0] * rawX[i] + m[1] * rawY[i] + m[2] - x[i];
        float dy = m[3] * rawX[i] + m[4] * rawY[i] + m[5] - y[i];
        if (dx * dx + dy * dy > MAX_ERROR_PX * MAX_ERROR_PX) return false; // one tap missed its target
    }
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

bool watchTouchRead(BruceTouchPoint &out) {
    static bool down = false;
    static uint32_t lastSeen = 0, lastReport = 0, downSince = 0;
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
    // One event per tap, then a slow repeat while the finger stays down. The input task wipes the
    // flags every few cycles, so during a menu long press the event must be raised on every read
    if (!down) {
        down = true;
        downSince = millis();
    } else if (!LongPress &&
               (millis() - downSince < REPEAT_DELAY_MS || millis() - lastReport < REPEAT_EVERY_MS)) {
        return false;
    }
    lastReport = millis();

    const float *m = calibration.m;
    float sx = m[0] * x + m[1] * y + m[2];
    float sy = m[3] * x + m[4] * y + m[5];
    fromRotation0(sx, sy);
    out.x = constrain((int)lroundf(sx), 0, PANEL - 1);
    out.y = constrain((int)lroundf(sy), 0, PANEL - 1);
    out.pressed = true;
    return true;
}

void calibrateWatchTouch() {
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
            Serial.printf("Touch target %d,%d raw %.0f,%.0f\n", TX[i], TY[i], rawX[i], rawY[i]);
            idealX[i] = TX[i];
            idealY[i] = TY[i];
            toRotation0(idealX[i], idealY[i]);
            drawTarget(TX[i], TY[i], i, true);
            vTaskDelay(250 / portTICK_PERIOD_MS);
        }
        if (cancelled) break;

        Calibration result;
        if (fit(rawX, rawY, idealX, idealY, result)) {
            calibration = result;
            loaded = true;
            save();
            saved = true;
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
