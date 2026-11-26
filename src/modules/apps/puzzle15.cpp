#include "puzzle15.h"
#include "apps_common.h"
#include <esp_random.h>

namespace {

uint8_t board[16]; // 0 = empty cell
int moves = 0;
bool won = false;

bool solved() {
    for (int i = 0; i < 15; i++)
        if (board[i] != i + 1) return false;
    return true;
}

// Starts from the solution and shuffles with legal moves, so it is always solvable
void newGame() {
    for (int i = 0; i < 15; i++) board[i] = i + 1;
    board[15] = 0;
    int blank = 15, previous = -1;
    for (int k = 0; k < 250 || solved(); k++) {
        int r = blank / 4, c = blank % 4, near[4], n = 0;
        if (r > 0) near[n++] = blank - 4;
        if (r < 3) near[n++] = blank + 4;
        if (c > 0) near[n++] = blank - 1;
        if (c < 3) near[n++] = blank + 1;
        int t = near[esp_random() % n];
        if (t == previous) continue;
        board[blank] = board[t];
        board[t] = 0;
        previous = blank;
        blank = t;
    }
    moves = 0;
    won = false;
}

// Slides the whole run of tiles between the tapped one and the empty cell
bool slide(int i) {
    if (won) return false;
    int blank = 0;
    while (board[blank]) blank++;
    int r = i / 4, c = i % 4, br = blank / 4, bc = blank % 4, step = 0;
    if (r == br && c != bc) step = c > bc ? 1 : -1;
    else if (c == bc && r != br) step = r > br ? 4 : -4;
    if (!step) return false;
    for (int k = blank; k != i; k += step) board[k] = board[k + step];
    board[i] = 0;
    moves++;
    won = solved();
    return true;
}

constexpr int HEADER_H = 24, CLOSE_W = 30, NEW_W = 52;
constexpr int CURSOR_NEW = 16; // PREV/NEXT also reach the "New" button

struct Layout {
    int left, right, top, gridX, gridY, cell;
};

Layout layout() {
    Layout l;
    l.left = BORDER_OFFSET_FROM_SCREEN_EDGE + 3;
    l.right = tftWidth - l.left;
    l.top = STATUS_BAR_HEIGHT - 1;
    l.gridY = l.top + HEADER_H + 2;
    l.cell = (tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - 2 - l.gridY) / 4;
    l.gridX = (tftWidth - 4 * l.cell) / 2;
    return l;
}

void drawHeader(const Layout &l, int cursor) {
    drawAppButton(l.left, l.top, CLOSE_W, HEADER_H, "x", false);
    drawAppButton(l.right - NEW_W, l.top, NEW_W, HEADER_H, "New", cursor == CURSOR_NEW);
    int x = l.left + CLOSE_W, w = l.right - NEW_W - x;
    tft.fillRect(x, l.top, w, HEADER_H, bruceConfig.bgColor);
    tft.setTextSize(FP);
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    String text = won ? "Risolto in " + String(moves) : "Mosse " + String(moves);
    tft.drawCentreString(text, x + w / 2, l.top + (HEADER_H - LH * FP) / 2, 1);
}

void drawCell(const Layout &l, int i, int cursor) {
    int x = l.gridX + (i % 4) * l.cell, y = l.gridY + (i / 4) * l.cell;
    if (board[i]) {
        drawAppButton(x, y, l.cell, l.cell, String(board[i]), i == cursor);
        // Tiles already in place get a second outline
        if (board[i] == i + 1 && i != cursor)
            tft.drawRoundRect(x + 3, y + 3, l.cell - 6, l.cell - 6, 3, bruceConfig.secColor);
    } else {
        tft.fillRect(x, y, l.cell, l.cell, bruceConfig.bgColor);
        if (i == cursor) tft.drawRoundRect(x + 1, y + 1, l.cell - 2, l.cell - 2, 4, bruceConfig.priColor);
    }
}

void drawAll(const Layout &l, int cursor) {
    drawHeader(l, cursor);
    for (int i = 0; i < 16; i++) drawCell(l, i, cursor);
}

} // namespace

void puzzle15App() {
    RawTouchScope touchScope;
    if (board[0] == 0 && board[1] == 0) newGame(); // otherwise resume the current game
    drawMainBorder();
    Layout l = layout();
    int cursor = 0;
    drawAll(l, cursor);

    while (true) {
        if (check(EscPress)) break;
        int step = 0;
        if (check(PrevPress)) step = CURSOR_NEW; // same as -1 modulo 17
        if (check(NextPress)) step = 1;
        if (step) {
            cursor = (cursor + step) % (CURSOR_NEW + 1);
            drawAll(l, cursor);
        }
        if (check(SelPress)) {
            if (cursor == CURSOR_NEW) {
                newGame();
                drawAll(l, cursor);
            } else if (slide(cursor)) {
                drawAll(l, cursor);
            }
        }

        int tx, ty;
        if (takeTap(tx, ty)) {
            if (ty < l.gridY) {
                if (tx < l.left + CLOSE_W + 6) break;
                if (tx >= l.right - NEW_W - 6) {
                    newGame();
                    drawAll(l, cursor);
                }
            } else {
                int col = (tx - l.gridX) / l.cell, row = (ty - l.gridY) / l.cell;
                if (tx >= l.gridX && col < 4 && row < 4) {
                    cursor = row * 4 + col;
                    slide(cursor);
                    drawAll(l, cursor);
                }
            }
        }
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}
