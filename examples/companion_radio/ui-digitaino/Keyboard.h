#pragma once

// On-screen keyboard for the joystick. Uses the whole screen, status bar
// included. Pure: the caller acts on KB_SUBMIT and KB_BACK.

#include "UIKit.h"

static const uint8_t KB_MAX_TEXT = 160;
// For uikit::drawConfirm() over the keyboard: hides the second text line and the
// character keys, and leaves the first text line and the wide keys whole.
static const int KB_CONFIRM_Y = 17;

enum KbLayer : uint8_t { KB_LOWER, KB_UPPER, KB_SYMBOLS, KB_LAYERS };

struct KeyboardState {
  char text[KB_MAX_TEXT + 1];
  uint8_t len;       // in bytes, as is max_len
  uint8_t max_len;
  uint8_t row, col;  // row 4 holds the wide keys; col stays 0..9 there too
  uint8_t layer;     // KbLayer
};

enum KbResult : uint8_t { KB_NONE, KB_SUBMIT, KB_BACK };

// `initial` may be NULL. max_len is capped at KB_MAX_TEXT.
void keyboardOpen(KeyboardState& s, const char* initial, uint8_t max_len);
// target: e.g. "To #hike". action_label: "send" or "save", at most 4 characters.
void renderKeyboard(DisplayDriver& d, const KeyboardState& s, const char* target, const char* action_label);
KbResult keyboardKey(KeyboardState& s, char key);
