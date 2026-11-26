#include "calculator.h"
#include "apps_common.h"

namespace {

constexpr int COLS = 4, ROWS = 5, KEYS = COLS * ROWS;
const char *const LABELS[KEYS] = {"C", "<", "%", "/", "7", "8", "9", "*",   "4", "5",
                                  "6", "-", "1", "2", "3", "+", "0", ".", "+/-", "="};
constexpr int CLOSE_W = 30, DISPLAY_H = 36;

String entry = "0";
String exprLine;
double acc = 0;
char pendingOp = 0;
bool fresh = true;
bool failed = false;

String fmt(double v) {
    if (isnan(v) || isinf(v)) return "Errore";
    char buf[32];
    snprintf(buf, sizeof buf, "%.9g", v);
    return String(buf);
}

void apply() {
    double b = entry.toDouble();
    switch (pendingOp) {
        case '+': acc += b; break;
        case '-': acc -= b; break;
        case '*': acc *= b; break;
        case '/':
            if (b == 0) failed = true;
            else acc /= b;
            break;
        default: acc = b;
    }
}

void pressKey(const char *k) {
    char c = k[0];
    if (failed && c != 'C') return;
    if (c >= '0' && c <= '9') {
        if (fresh) {
            entry = String(c);
            fresh = false;
        } else if (entry.length() < 11) {
            entry = (entry == "0") ? String(c) : entry + c;
        }
    } else if (c == '.') {
        if (fresh) {
            entry = "0.";
            fresh = false;
        } else if (entry.indexOf('.') < 0 && entry.length() < 10) {
            entry += ".";
        }
    } else if (c == 'C') {
        entry = "0";
        exprLine = "";
        acc = 0;
        pendingOp = 0;
        fresh = true;
        failed = false;
    } else if (c == '<') {
        if (!fresh) {
            entry.remove(entry.length() - 1);
            if (entry.length() == 0 || entry == "-") entry = "0";
        }
    } else if (c == '%') {
        entry = fmt(entry.toDouble() / 100.0);
        fresh = true;
    } else if (c == '+' && k[1] == '/') {
        if (entry != "0") entry = entry.startsWith("-") ? entry.substring(1) : "-" + entry;
    } else if (c == '+' || c == '-' || c == '*' || c == '/') {
        if (!fresh || pendingOp == 0) apply();
        if (failed) {
            entry = "Errore";
            return;
        }
        entry = fmt(acc);
        pendingOp = c;
        fresh = true;
        exprLine = entry + " " + String(c);
    } else if (c == '=' && pendingOp) {
        String left = fmt(acc) + " " + String(pendingOp) + " " + entry + " =";
        apply();
        if (failed) {
            entry = "Errore";
            return;
        }
        entry = fmt(acc);
        pendingOp = 0;
        fresh = true;
        exprLine = left;
    }
}

struct Layout {
    int x, y, w, keyY, keyW, keyH;
};

Layout layout() {
    Layout l;
    l.x = BORDER_OFFSET_FROM_SCREEN_EDGE + 3;
    l.y = STATUS_BAR_HEIGHT - 1;
    l.w = tftWidth - 2 * l.x;
    l.keyY = l.y + DISPLAY_H;
    l.keyW = l.w / COLS;
    l.keyH = (tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - 2 - l.keyY) / ROWS;
    return l;
}

void drawDisplay(const Layout &l) {
    int x = l.x + CLOSE_W, w = l.w - CLOSE_W;
    tft.fillRect(x, l.y, w, DISPLAY_H, bruceConfig.bgColor);
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FP);
    tft.drawRightString(exprLine, x + w - 2, l.y + 2, 1);
    tft.setTextSize(FM);
    tft.drawRightString(entry, x + w - 2, l.y + 4 + LH * FP, 1);
}

void drawKey(const Layout &l, int i, bool selected) {
    drawAppButton(
        l.x + (i % COLS) * l.keyW, l.keyY + (i / COLS) * l.keyH, l.keyW, l.keyH, LABELS[i], selected
    );
}

} // namespace

void calculatorApp() {
    RawTouchScope touchScope;
    drawMainBorder();
    Layout l = layout();
    int cursor = 0;
    drawAppButton(l.x, l.y + 4, CLOSE_W, DISPLAY_H - 8, "x", false);
    drawDisplay(l);
    for (int i = 0; i < KEYS; i++) drawKey(l, i, i == cursor);

    auto select = [&](int i) {
        if (i == cursor) return;
        drawKey(l, cursor, false);
        cursor = i;
        drawKey(l, cursor, true);
    };

    while (true) {
        if (check(EscPress)) break;
        if (check(PrevPress)) select((cursor + KEYS - 1) % KEYS);
        if (check(NextPress)) select((cursor + 1) % KEYS);
        if (check(SelPress)) {
            pressKey(LABELS[cursor]);
            drawDisplay(l);
        }

        int tx, ty;
        if (takeTap(tx, ty)) {
            if (ty < l.keyY) {
                if (tx < l.x + CLOSE_W + 6) break;
            } else {
                int col = (tx - l.x) / l.keyW, row = (ty - l.keyY) / l.keyH;
                if (tx >= l.x && col < COLS && row < ROWS) {
                    select(row * COLS + col);
                    pressKey(LABELS[cursor]);
                    drawDisplay(l);
                }
            }
        }
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}
