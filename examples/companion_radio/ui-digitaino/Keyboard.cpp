#include "Keyboard.h"

#include <stdio.h>

using namespace uikit;

static const uint8_t COLS = 10;
static const uint8_t CHAR_ROWS = 4;      // the wide keys are the row after these
static const int GRID_X = 4, GRID_Y = 24;
static const int CELL_W = 12, CELL_H = 8;
static const uint8_t TEXT_CHARS = 21;    // per line
static const uint8_t TEXT_LINES = 2;

// Every printable ASCII character is on some layer
static const char LAYERS[KB_LAYERS][CHAR_ROWS][COLS + 1] = {
  { "qwertyuiop", "asdfghjkl'", "zxcvbnm,.?", "1234567890" },
  { "QWERTYUIOP", "ASDFGHJKL\"", "ZXCVBNM;:!", "1234567890" },
  { "!\"#$%&/()=", "+-*_:;@<>?", "[]{}\\|^~`.", "1234567890" },
};
static const char LAYER_KEY_LABELS[KB_LAYERS][4] = { "ABC", "#+=", "abc" };   // the layer it leads to

enum WideKey : uint8_t { WK_LAYER, WK_SPACE, WK_DEL, WK_ACTION, WK_COUNT };

// First column of each wide key. The outer two extend to the screen edges.
static const uint8_t WIDE_COL[WK_COUNT + 1] = { 0, 2, 6, 8, COLS };

static uint8_t wideKeyAt(uint8_t col) {
  uint8_t k = 0;
  while (k + 1 < WK_COUNT && col >= WIDE_COL[k + 1]) k++;
  return k;
}

static bool isContinuation(char c) { return ((uint8_t)c & 0xC0) == 0x80; }

void keyboardOpen(KeyboardState& s, const char* initial, uint8_t max_len) {
  memset(&s, 0, sizeof(s));
  s.max_len = max_len > KB_MAX_TEXT ? KB_MAX_TEXT : max_len;
  if (!initial) return;
  s.len = strnlen(initial, s.max_len);
  if (initial[s.len]) {   // cut: not in the middle of a UTF-8 character
    while (s.len > 0 && isContinuation(initial[s.len])) s.len--;
  }
  memcpy(s.text, initial, s.len);
}

static void append(KeyboardState& s, char c) {
  if (s.len >= s.max_len) return;
  s.text[s.len++] = c;
  s.text[s.len] = 0;
}

static void removeLast(KeyboardState& s) {
  while (s.len > 0 && isContinuation(s.text[s.len - 1])) s.len--;
  if (s.len > 0) s.len--;
  s.text[s.len] = 0;
}

// The last lines of the text with the cursor. It scrolls by whole lines, so
// characters do not move while a line is being typed.
static void drawText(DisplayDriver& d, const KeyboardState& s) {
  char buf[KB_MAX_TEXT + 2];
  d.translateUTF8ToBlocks(buf, s.text, KB_MAX_TEXT + 1);
  strcat(buf, "_");
  int last = (strlen(buf) - 1) / TEXT_CHARS;
  int first = last < TEXT_LINES ? 0 : last - TEXT_LINES + 1;
  for (int i = first; i <= last; i++) {
    drawTextClipped(d, 1, CHAR_H * (1 + i - first), TEXT_CHARS, buf + i * TEXT_CHARS);
  }
}

static void drawWideKeys(DisplayDriver& d, const KeyboardState& s, const char* action_label) {
  const char* labels[WK_COUNT] = { LAYER_KEY_LABELS[s.layer], "space", "del", action_label };
  const int y = GRID_Y + CHAR_ROWS * CELL_H;
  for (uint8_t k = 0; k < WK_COUNT; k++) {
    // From the separator on the left (or the screen edge) to the next one
    int x0 = k == 0 ? 0 : GRID_X + WIDE_COL[k] * CELL_W + 1;
    int x1 = k == WK_COUNT - 1 ? SCREEN_W : GRID_X + WIDE_COL[k + 1] * CELL_W;
    d.setColor(UIColor::primary_txt);
    if (k > 0) d.fillRect(x0 - 1, y, 1, CELL_H);
    if (s.row == CHAR_ROWS && wideKeyAt(s.col) == k) {
      d.fillRect(x0, y - 1, x1 - x0, CELL_H + 1);
      d.setColor(UIColor::window_bkg);
    }
    int w = d.getTextWidth(labels[k]) - 1;   // without the gap after the last character
    drawTextClipped(d, x0 + (x1 - x0 - w) / 2, y, 5, labels[k]);
  }
}

void renderKeyboard(DisplayDriver& d, const KeyboardState& s, const char* target, const char* action_label) {
  char buf[8];
  d.setTextSize(1);
  d.setColor(UIColor::primary_txt);
  snprintf(buf, sizeof(buf), "%u/%u", (unsigned)s.len, (unsigned)s.max_len);
  drawSplitText(d, 1, 0, 127, target, buf);
  drawText(d, s);

  for (uint8_t r = 0; r < CHAR_ROWS; r++) {
    for (uint8_t c = 0; c < COLS; c++) {
      int x = GRID_X + c * CELL_W, y = GRID_Y + r * CELL_H;
      bool selected = r == s.row && c == s.col;
      if (selected) d.fillRect(x, y - 1, CELL_W, CELL_H + 1);
      d.setColor(selected ? UIColor::window_bkg : UIColor::primary_txt);
      drawTextClipped(d, x + 3, y, 1, &LAYERS[s.layer][r][c]);
      d.setColor(UIColor::primary_txt);
    }
  }
  drawWideKeys(d, s, action_label ? action_label : "");
  d.setColor(UIColor::primary_txt);
}

// One key to the side; dir is 1 or COLS - 1. A wide key is left through its
// edge, so Up from the next one goes to the nearest column.
static void moveSideways(KeyboardState& s, uint8_t dir) {
  uint8_t from = wideKeyAt(s.col);
  do {
    s.col = (s.col + dir) % COLS;
  } while (s.row == CHAR_ROWS && wideKeyAt(s.col) == from);
}

KbResult keyboardKey(KeyboardState& s, char key) {
  switch ((uint8_t)key) {
    case KEY_UP:     s.row = (s.row + CHAR_ROWS) % (CHAR_ROWS + 1); break;
    case KEY_DOWN:   s.row = (s.row + 1) % (CHAR_ROWS + 1); break;
    case KEY_LEFT:   moveSideways(s, COLS - 1); break;
    case KEY_RIGHT:  moveSideways(s, 1); break;
    case KEY_CANCEL: return KB_BACK;
    case KEY_ENTER:
      if (s.row < CHAR_ROWS) {
        append(s, LAYERS[s.layer][s.row][s.col]);
        break;
      }
      switch (wideKeyAt(s.col)) {
        case WK_LAYER:  s.layer = (s.layer + 1) % KB_LAYERS; break;
        case WK_SPACE:  append(s, ' '); break;
        case WK_DEL:    removeLast(s); break;
        case WK_ACTION: return s.len > 0 ? KB_SUBMIT : KB_NONE;
      }
      break;
  }
  return KB_NONE;
}
