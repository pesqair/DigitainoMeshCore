#pragma once

// Shared drawing and list logic for the on-device UI.
//
// Everything here is pure: no Arduino, no globals, no clock. It builds both for
// the firmware and natively, where test/test_ui_snapshots renders it to PNGs.

#include <stddef.h>
#include <stdint.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/ui/UIScreen.h>

namespace uikit {

static const int SCREEN_W = 128;
static const int SCREEN_H = 64;
static const int CHAR_W = 6;
static const int CHAR_H = 8;
static const int STATUS_BAR_H = 14;
static const int HEADER_Y = STATUS_BAR_H;
static const int HEADER_H = 10;
static const int LIST_Y = 25;
static const int LIST_ROW_H = 10;
static const uint8_t LIST_ROWS = 4;

static const int SIGNAL_BARS_W = 11;
static const int BATTERY_W = 8;
static const int BATTERY_H = 11;

// --- Glyphs and text in the CURRENT colour (so they work on inverted areas) ---

// bars is 0..4 (values outside are clamped). H is the glyph height: 10 in a
// status bar row, 7 or 8 in a list row.
void drawSignalBars(DisplayDriver& d, int x, int y, int bars, bool up_arrow, int H);
void drawBattery(DisplayDriver& d, int x, int y, int percent);
// Draws at most max_chars characters, cutting without an ellipsis.
void drawTextClipped(DisplayDriver& d, int x, int y, int max_chars, const char* str);

// --- Composite elements. These set their own colours and leave primary_txt set ---

// `right` may be NULL or empty in both.
void drawHeader(DisplayDriver& d, const char* title, const char* right);
void drawListRow(DisplayDriver& d, int row, bool selected, const char* text, const char* right);

// --- List selection ---

struct ListState {
  uint8_t count, sel, top;
};

// Up/Down are always consumed (true), also at the ends, where they do nothing.
bool listKey(ListState& s, char key, uint8_t visible);
// Call when the number of rows changes; keeps sel and top valid.
void listClamp(ListState& s, uint8_t count, uint8_t visible);

// --- Confirm dialog ---

struct ConfirmState {
  const char* question;
  bool yes_selected;    // start with false: the safe answer is the default
};

enum ConfirmResult : uint8_t { CONFIRM_NONE, CONFIRM_YES, CONFIRM_NO };

void drawConfirm(DisplayDriver& d, const ConfirmState& s);
ConfirmResult confirmKey(ConfirmState& s, char key);

// --- Formatters ---

// "5s", "59m", "3h", "2d", capped at "99d". Never more than 3 characters.
void formatAge(char* buf, size_t n, uint32_t age_s);

}  // namespace uikit
